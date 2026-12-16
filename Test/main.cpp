#include "MaterialShading.h"
#include "../Engine/UI/FWidgetFontAtlas.h"
#include "../Engine/UI/UButton.h"
#include "../Engine/UI/UProgressBar.h"
#include "../Engine/UI/UCanvasPanel.h"
#include "../Engine/UI/FWidgetTextureCache.h"
#include <sstream>
#include <iostream>
// Build: Engine.sln Debug|Win32 /m:1 /nr:false with _CL_=/FS.
// Bounded current gate: bin/Test.exe --render-performance-selftest (see README for all gates).
// ---------------------------------------------------------------------------
// Historical educational mesh demo (--demo), driven by the Engine framework.
//   Key 1 = CPU software rasterizer  (flat white silhouette, Q1)
//   Key 2 = GPU mesh ray tracer      (Blinn-Phong shaded sphere)   [default]
//   Key 3 = depth-buffer debug view  (grayscale, nearer = brighter; Q1 deliverable)
//   Key 4 = HYBRID: CPU raster G-buffer + GPU shadow ray (sphere shadow on wall)
//   Key 5 = imported OBJ cube (GPU ray traced, rotating) -- OBJ import end-to-end
//   Key 6 = imported FBX (Assimp) mesh (GPU ray traced, rotating)
//   ESC/Q = quit
//   Run with "--fbxtest" for a headless FBX import self-test (no window).
// (Test harness -- not engine source.)
// ---------------------------------------------------------------------------
#include <GL/glew.h>
#define GLFW_DLL
#include <GLFW/glfw3.h>

#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <memory>
#include <new>
#include <limits>
#include <filesystem>
#include <chrono>
#include <array>
#include <thread>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "ImGuizmo.h"
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

#if defined(_MSC_VER)
#pragma warning(disable : 4996) // Regression gates intentionally exercise deprecated renderers.
#endif
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Engine.h"
#include "FEngineLoop.h"
#include "../Engine/RHI/Vulkan/FVulkanDevice.h"
#include "../Engine/RHI/Vulkan/VulkanInclude.h"
#include "FImGuiVulkanRenderer.h"
#include "FOpenGLCommandList.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <stb_image.h>
#include "ACamera.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "ULandscapeComponent.h"
#include "ALight.h"
#include "PointLightComponent.h"
#include "FTransform.h"
#include "UFrameBuffer.h"
#include "UGBuffer.h"
#include "URasterizer.h"
#include "UMeshRayTracer.h"
#include "FDeprecatedWorldRenderExecutor.h"
#include "../Engine/Developer/FDeveloperWorldRenderRoute.h"
#include "UHybridPass.h"
#include "UObjImporter.h"
#include "UFbxImporter.h"
#include "EditorEngine.h"
#include "GameEngine.h"
#include "FRenderScene.h"
#include "UHardwareGBuffer.h"
#include "UHardwareRasterizer.h"
#include "FOpenGLDevice.h"
#include "RHIDeviceFactory.h"
#include "FGlobalShaderMap.h"
#include "FRayReconstructionShaders.h"
#include "UGPUMeshCache.h"
#include "FWorldSerializer.h"
#include "FArchive.h"
#include "URenderer.h"
#include "URasterLightingPass.h"
#include "UHybridPresentationPass.h"
#include "USkyHDRI.h"
#include "FSceneRenderer.h"
#include "FScene.h"
#include "FRenderTarget.h"
#include "FRenderQuality.h"
#include "FRenderQualityCVars.h"
#include "UWorld.h"
#include "FRenderMath.h"
#include "UGL33RayTracingBackend.h"
#include "UGL43RayTracingBackend.h"
#include "FRaySceneCache.h"
#include "UVulkanRayTracingBackend.h"
#include "FConsoleManager.h"
#include "FPrimitiveSceneProxy.h"

static unsigned TestRasterProgram(const UHardwareRasterizer& rasterizer) {
    auto* pipeline=rasterizer.PipelineForTesting(); return pipeline ? pipeline->NativeHandle() : 0;
}
static unsigned TestMaterialTexture(const UHardwareRasterizer& rasterizer, const Material* material) {
    auto* texture=rasterizer.MaterialTextureForTesting(material); return texture ? texture->NativeHandle() : 0;
}
// GL-only test bridge: production G-buffer exposes RHI attachments, not FBO names.
static std::unique_ptr<FRHITexture> TestHDRTarget(FRHIDevice& device, int width, int height)
{
    FRHITextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = ERHIPixelFormat::RGBA16F;
    desc.renderTarget = true;
    return device.CreateTexture(desc);
}

static glm::vec4 TestReadHDRPixel(const FRHITexture& texture, int x, int y)
{
    GLint previous = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, texture.NativeHandle(), 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glm::vec4 pixel(0.0f);
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, &pixel[0]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previous);
    glDeleteFramebuffers(1, &framebuffer);
    return pixel;
}

static bool TestRenderLighting(URasterLightingPass& lighting, FRHIDevice& device,
                               const FRenderScene& scene, const FRenderQuality& quality,
                               const UHardwareGBuffer& gbuffer, FRHITexture& target,
                               std::string& diagnostic, const FRayEffectOutputs& effects = {})
{
    const auto wrap = [&](const std::optional<FRenderOutputView>& view) -> std::unique_ptr<FRHITexture> {
        if (!view || !view->valid || !view->identity ||
            view->width != target.Desc().width || view->height != target.Desc().height)
            return {};
        FRHITextureDesc desc;
        desc.width = view->width;
        desc.height = view->height;
        desc.format = ERHIPixelFormat::RGBA16F;
        return device.RegisterExternalTexture(desc, view->identity);
    };
    auto gi = wrap(effects.globalIlluminationTarget);
    auto mask = wrap(effects.shadowMaskTarget);
    auto commands = device.CreateCommandList();
    return commands &&
        lighting.Render(scene, quality, gbuffer, target, device, *commands,
                        ERasterLightingStage::Indirect, &diagnostic, nullptr, nullptr,
                        effects.globalIlluminationResource ? effects.globalIlluminationResource : gi.get()) &&
        lighting.Render(scene, quality, gbuffer, target, device, *commands,
                        ERasterLightingStage::Direct, &diagnostic, nullptr,
                        effects.shadowMaskResource ? effects.shadowMaskResource : mask.get()) &&
        lighting.RenderReflections(gbuffer, target, effects, device, *commands, &diagnostic);
}
static GLuint TestGBufferFramebuffer(const UHardwareGBuffer& buffer) {
    static GLuint name=0;
    if (!name) glGenFramebuffers(1,&name);
    GLint oldDraw=0, oldRead=0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&oldDraw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&oldRead);
    glBindFramebuffer(GL_FRAMEBUFFER,name);
    GLenum attachments[8]{};
    for (unsigned i=0;i<8;++i) {
        auto* tex=buffer.ColorTexture(i);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0+i,GL_TEXTURE_2D,tex ? tex->NativeHandle() : 0,0);
        attachments[i]=GL_COLOR_ATTACHMENT0+i;
    }
    auto* depth=buffer.DepthTexture();
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,depth ? depth->NativeHandle() : 0,0);
    glDrawBuffers(8,attachments);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,oldDraw); glBindFramebuffer(GL_READ_FRAMEBUFFER,oldRead);
    return name;
}
// Load a model trying a few candidate directories (working dir varies between
// running from bin\ and VS's project dir).
static std::vector<UMesh*> LoadFbxAny(const char* name)
{
    const char* dirs[] = { "", "bin/", "Test/Fixtures/", "Test/models/", "models/", "../Test/models/" };
    for (const char* d : dirs)
    {
        std::vector<UMesh*> v = UFbxImporter::Load((std::string(d) + name).c_str());
        if (!v.empty()) return v;
    }
    return {};
}

// A cube .obj with per-face normals -- written to disk then loaded back through
// the importer, so mode 5 exercises the real file path end-to-end.
static const char* CUBE_OBJ =
    "# demo cube\n"
    "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
    "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
    "vn 0 0 -1\nvn 0 0 1\nvn 0 -1 0\nvn 0 1 0\nvn -1 0 0\nvn 1 0 0\n"
    "f 1//1 4//1 3//1 2//1\nf 5//2 6//2 7//2 8//2\n"
    "f 1//3 2//3 6//3 5//3\nf 3//4 4//4 8//4 7//4\n"
    "f 5//5 8//5 4//5 1//5\nf 2//6 3//6 7//6 6//6\n";

// Append a mesh's world-space triangle vertices (3 per triangle) to `out`.
static void appendWorldTris(const UMesh& m, const glm::mat4& model,
                            std::vector<glm::vec3>& out)
{
    const int n = m.triangleCount();
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 3; ++k)
        {
            const glm::vec3 p = m.vertices[m.indices[3 * i + k]].position;
            out.push_back(glm::vec3(model * glm::vec4(p, 1.0f)));
        }
}

class MeshDemo : public Engine
{
protected:
    void OnStartup() override
    {
        // --- sphere (caster), world radius 2 at (0,0,-7) ---
        gSphere_ = UMesh::GenerateSphere(2.0f, 32, 16);

        gSphere_->material.baseColor        = glm::vec3(0.55f, 0.60f, 0.85f);

        gSphere_->material.roughness = 0.20000000f;
        sphereModel_ = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -7));

        // --- back wall (receiver), facing +z at z=-12 ---
        gWall_ = new UMesh();
        const float W = 15.0f, Z = -12.0f;
        gWall_->vertices = {
            {{-W,-W, Z},{0,0,1},{0,0}}, {{ W,-W, Z},{0,0,1},{1,0}},
            {{ W, W, Z},{0,0,1},{1,1}}, {{-W, W, Z},{0,0,1},{0,1}},
        };
        gWall_->indices = { 0,1,2, 0,2,3 };
        gWall_->material.baseColor = glm::vec3(0.75f, 0.75f, 0.78f);
        wallModel_ = glm::mat4(1.0f);

        gpu_.Init();
        gpu_.UploadMesh(*gSphere_, sphereModel_);

        // hybrid: static scene triangles (sphere + wall) for shadow occlusion
        hybrid_.Init();
        std::vector<glm::vec3> tris;
        appendWorldTris(*gSphere_, sphereModel_, tris);
        appendWorldTris(*gWall_,   wallModel_,   tris);
        hybrid_.UploadSceneTriangles(tris);

        // --- OBJ import end-to-end: write a cube .obj, load it, ray trace it ---
        { std::ofstream f("demo_cube.obj"); f << CUBE_OBJ; }
        gCube_ = UObjImporter::Load("demo_cube.obj");
        if (gCube_)
        {

            gCube_->material.baseColor        = glm::vec3(0.85f, 0.55f, 0.30f); // warm orange

            gCube_->material.roughness = 0.24253563f;
            gpuCube_.Init();
        }

        // --- FBX import end-to-end (Assimp) ---
        std::vector<UMesh*> fbx = LoadFbxAny("box.fbx");
        if (!fbx.empty())
        {
            gFbx_ = fbx[0];                       // first mesh (box = single mesh)
            for (size_t i = 1; i < fbx.size(); ++i) delete fbx[i];

            gFbx_->material.baseColor        = glm::vec3(0.45f, 0.80f, 0.55f); // green

            gFbx_->material.roughness = 0.21821789f;
            gpuFbx_.Init();
        }
    }

    void Render() override
    {
        if (KeyDown(GLFW_KEY_1)) mode_ = 1;
        if (KeyDown(GLFW_KEY_2)) mode_ = 2;
        if (KeyDown(GLFW_KEY_3)) mode_ = 3;
        if (KeyDown(GLFW_KEY_4)) mode_ = 4;
        if (KeyDown(GLFW_KEY_5) && gCube_) mode_ = 5;
        if (KeyDown(GLFW_KEY_6) && gFbx_)  mode_ = 6;

        if (mode_ == 2)
        {
            gpu_.RenderFrame(cam_, Width(), Height());
            return;
        }

        if (mode_ == 5)
        {
            // rotate the imported cube so several faces show (GLM rotate = degrees)
            spin_ += 0.4f;
            glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -7));
            m = glm::rotate(m, spin_,  glm::vec3(0, 1, 0));
            m = glm::rotate(m, 22.0f,  glm::vec3(1, 0, 0));
            m = glm::scale (m, glm::vec3(1.7f));
            gpuCube_.UploadMesh(*gCube_, m);          // re-bake world triangles each frame
            gpuCube_.RenderFrame(cam_, Width(), Height());
            return;
        }

        if (mode_ == 6)
        {
            spin_ += 0.4f;
            glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -7));
            m = glm::rotate(m, spin_, glm::vec3(0, 1, 0));
            m = glm::rotate(m, 18.0f, glm::vec3(1, 0, 0));
            m = glm::scale (m, glm::vec3(2.2f));       // box.fbx is a small unit cube
            gpuFbx_.UploadMesh(*gFbx_, m);
            gpuFbx_.RenderFrame(cam_, Width(), Height());
            return;
        }

        if (mode_ == 4)
        {
            // CPU primary visibility -> G-buffer (sphere + wall)
            UGBuffer gb; gb.Init(Width(), Height()); gb.Clear();
            URasterizer R;
            FTransform xf;
            xf.view     = FTransform::MakeView(cam_);
            xf.proj     = FTransform::MakeProjFCG(cam_.l, cam_.r, cam_.b, cam_.t, -cam_.d, -1000.0f);
            xf.viewport = FTransform::MakeViewport(Width(), Height());

            xf.model = sphereModel_;
            R.DrawMeshGBuffer(*gSphere_, xf, gSphere_->material.baseColor, gb);
            xf.model = wallModel_;
            R.DrawMeshGBuffer(*gWall_, xf, gWall_->material.baseColor, gb);

            // GPU shadow + Blinn-Phong shading
            hybrid_.UploadGBuffer(gb);
            hybrid_.Render(cam_, glm::vec3(6, 6, -4), glm::vec3(1.0f), Width(), Height());
            return;
        }

        // CPU rasterizer (Q1 path) ??modes 1 (white silhouette) and 3 (depth view)
        UFrameBuffer fb;
        fb.Init(Width(), Height());
        fb.Clear(glm::vec3(0.0f));
        FTransform xf;
        xf.model    = sphereModel_;
        xf.view     = glm::mat4(1.0f);
        xf.proj     = FTransform::MakeProjFCG(-0.1f, 0.1f, -0.1f, 0.1f, -0.1f, -1000.0f);
        xf.viewport = FTransform::MakeViewport(Width(), Height());
        URasterizer R;
        R.DrawMesh(*gSphere_, xf, glm::vec3(1.0f), fb);
        if (mode_ == 3) fb.ToDepthImage(buf_);
        else            fb.ToOutputImage(buf_);
        glDrawPixels(Width(), Height(), GL_RGB, GL_FLOAT, buf_.data());
    }

private:
    UMesh*          gSphere_ = nullptr;
    UMesh*          gWall_   = nullptr;
    UMesh*          gCube_   = nullptr;
    UMesh*          gFbx_    = nullptr;
    glm::mat4       sphereModel_{1.0f};
    glm::mat4       wallModel_{1.0f};
    UMeshRayTracer  gpu_;
    UMeshRayTracer  gpuCube_;
    UMeshRayTracer  gpuFbx_;
    UHybridPass     hybrid_;
    ACamera         cam_;
    int             mode_ = 2;
    float           spin_ = 0.0f;
    std::vector<float> buf_;
};

// HW6 visual harness: the exact assignment setup (unit->radius-2 sphere at
// (0,0,-7), Blinn-Phong ka/kd/ks/p, point light (-4,4,-3), white ambient 0.2,
// eye 0, FCG frustum l/r/b/t=+-0.1 n=-0.1 f=-1000, viewport 1024). Keys:
//   1 = Flat   2 = Gouraud   3 = Phong   (compare against the reference images)
class HW6Demo : public Engine
{
protected:
    void OnStartup() override
    {
        sphere_ = UMesh::GenerateSphere(2.0f, 32, 16);

        mat_.baseColor = glm::vec3(0.0f, 0.5f, 0.0f);

        mat_.roughness = 0.17407766f;
        model_ = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -7.0f));
    }
    void Render() override
    {
        if (KeyDown(GLFW_KEY_1)) shading_ = EShadingModel::Flat;
        if (KeyDown(GLFW_KEY_2)) shading_ = EShadingModel::Gouraud;
        if (KeyDown(GLFW_KEY_3)) shading_ = EShadingModel::Phong;

        UFrameBuffer fb; fb.Init(Width(), Height()); fb.Clear(glm::vec3(0.0f));
        FTransform xf;
        xf.model    = model_;
        xf.view     = glm::mat4(1.0f);                                       // eye 0, axis basis
        xf.proj     = FTransform::MakeProjFCG(-0.1f, 0.1f, -0.1f, 0.1f, -0.1f, -1000.0f);
        xf.viewport = FTransform::MakeViewport(Width(), Height());
        FShadeParams sp;
        sp.lightPos = glm::vec3(-4.0f, 4.0f, -3.0f);
        sp.lightColor = glm::vec3(1.0f);
        sp.ambient = glm::vec3(0.2f);
        sp.eye = glm::vec3(0.0f);

        URasterizer R;
        R.DrawMeshShaded(*sphere_, xf, &mat_, sp, shading_, fb);
        fb.ToOutputImage(buf_);
        glDrawPixels(Width(), Height(), GL_RGB, GL_FLOAT, buf_.data());
    }
private:
    UMesh*        sphere_ = nullptr;
    Material      mat_;
    glm::mat4     model_{1.0f};
    EShadingModel shading_ = EShadingModel::Flat;
    std::vector<float> buf_;
};

// Headless FBX import self-test (page 6 gates) -- no GL window.
static int RunFbxGates()
{
    int pass = 0, fail = 0;
    auto ck = [&](const char* t, const char* w, bool ok)
    { std::printf("[%s] %s -> %s\n", t, w, ok ? "PASS" : "FAIL"); ok ? ++pass : ++fail; };

    std::vector<UMesh*> meshes = LoadFbxAny("box.fbx");
    ck("T6", "box.fbx loaded (>=1 mesh)", !meshes.empty());

    if (!meshes.empty())
    {
        UMesh* m = meshes[0];
        std::printf("    (box.fbx: %d meshes, mesh0 = %d verts, %d tris)\n",
                    (int)meshes.size(), (int)m->vertices.size(), m->triangleCount());
        ck("T1", "box has 12 triangles (cube)", m->triangleCount() == 12);

        bool nrm = true;
        for (auto& v : m->vertices)
            if (std::fabs(glm::length(v.normal) - 1.0f) > 1e-2f) nrm = false;
        ck("T4", "all normals unit length", nrm);
        ck("T3", "all faces triangulated (indices % 3 == 0)", m->indices.size() % 3 == 0);
    }

    auto bad = LoadFbxAny("definitely_missing_zzz.fbx");
    ck("T9", "missing fbx -> empty vector (no crash)", bad.empty());

    for (UMesh* m : meshes) delete m;
    std::printf("=== fbx gates: %d passed, %d failed ===\n", pass, fail);
    return fail == 0 ? 0 : 1;
}

static bool CheckAssimpSpecular()
{
    auto check = [](const char* path, const std::string& data, float expected) {
        std::ofstream(path) << data;
        auto meshes = UFbxImporter::Load(path);
        std::remove(path);
        const float actual = meshes.size() == 1 ? meshes.front()->material.specular : -1.0f;
        for (UMesh* mesh : meshes) delete mesh;
        const bool ok = std::abs(actual - expected) < 1e-6f;
        std::printf("[%s] %s Specular %.4f expected %.4f\n", ok ? "PASS" : "FAIL", path, actual, expected);
        return ok;
    };
    const auto gltf = [](const std::string& factor) {
        return R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_specular"],
"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
"bufferViews":[{"buffer":0,"byteLength":36}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],
"max":[1,1,0]}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"materials":[{"pbrMetallicRoughness":{"metallicFactor":0},"extensions":{"KHR_materials_specular":{"specularFactor":)" + factor + R"(}}}],
"nodes":[{"mesh":0}],
"scenes":[{"nodes":[0]}],
"scene":0})";
    };
    return check("mesh_specular.tmp.gltf", gltf("1"), 0.5f) &&
           check("mesh_specular.tmp.gltf", gltf("0.4"), 0.2f) &&
           // Bundled Assimp omits the extension at zero unless the color is also authored.
           check("mesh_specular.tmp.gltf", gltf(R"(0,"specularColorFactor":[0.7,0.7,0.7])"), 0.f) &&
           check("mesh_specular.tmp.fbx", R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
Objects:  {
    Geometry: 1, "Geometry::Tri", "Mesh" {
        Vertices: *9 { a: 0,0,0, 1,0,0, 0,1,0 }
        PolygonVertexIndex: *3 { a: 0,1,-3 }
        LayerElementMaterial: 0 {
            Version: 101
            Name: ""
            MappingInformationType: "AllSame"
            ReferenceInformationType: "IndexToDirect"
            Materials: *1 { a: 0 }
        }
        Layer: 0 {
            Version: 100
            LayerElement:  {
                Type: "LayerElementMaterial"
                TypedIndex: 0
            }
        }
    }
    Model: 2, "Model::Tri", "Mesh" {
        Version: 232
    }
    Material: 3, "Material::Glass", "" {
        Version: 102
        ShadingModel: "phong"
        Properties70:  {
            P: "DiffuseColor", "Color", "", "A",0.7,0.4,0.2
            P: "SpecularColor", "Color", "", "A",0.06,0.06,0.06
            P: "SpecularFactor", "Number", "", "A",0.5
            P: "Shininess", "Number", "", "A",20
        }
    }
}
Connections:  {
    C: "OO",1,2
    C: "OO",2,0
    C: "OO",3,2
}
)", 0.375f); // 0.06 * 0.5 / 0.08
}

// Headless Task 5 importer completion gate. Assimp selects its importer from
// file contents/extension, so a tiny generated OBJ exercises the same
// UFbxImporter::ConvertMesh completion path without a checked-in binary asset.
static int RunMeshRevisionGates()
{
    const char* path = "mesh_revision_assimp.tmp.obj";
    const char* materialPath = "mesh_revision_assimp.tmp.mtl";
    {
        std::ofstream obj(path);
        obj << "mtllib " << materialPath << "\n"
               "usemtl Fixture\n"
               "v 0 0 0\n"
               "v 1 0 0\n"
               "v 0 1 0\n"
               "f 1 2 3\n";
    }
    const auto loadMaterial = [&](const char* pbrKeys) {
        {
            std::ofstream mtl(materialPath);
            mtl << "newmtl Fixture\nKd 0.15 0.20 0.3\nKs 0.95 0.7 0.6\nNs 100\nKe 0.05 0.1 0.2\n" << pbrKeys;
        }
        return UFbxImporter::Load(path);
    };

    UMesh baseline;
    std::vector<UMesh*> meshes = loadMaterial("");
    const bool passed = meshes.size() == 1 &&
                        meshes[0]->triangleCount() == 1 &&
                        meshes[0]->GeometryRevision() == baseline.GeometryRevision() + 1;

    for (UMesh* mesh : meshes) delete mesh;
    meshes = loadMaterial("Pr 0.35\n");
    const Material defaults;
    const bool importedPbr = meshes.size() == 1 && meshes[0]->material.baseColor == defaults.baseColor &&
        meshes[0]->material.metallic == defaults.metallic &&
        std::abs(meshes[0]->material.roughness - 0.35f) < 0.001f &&
        meshes[0]->material.emissive == glm::vec3(0.05f, 0.1f, 0.2f);
    if (!importedPbr && meshes.size() == 1) {
        const auto& m = meshes.front()->material;
        std::printf("Assimp PBR material base=(%.3f,%.3f,%.3f) metallic=%.3f roughness=%.3f emissive=(%.3f,%.3f,%.3f)\n",
                    m.baseColor.r, m.baseColor.g, m.baseColor.b, m.metallic, m.roughness, m.emissive.r, m.emissive.g, m.emissive.b);
    }
    for (UMesh* mesh : meshes) delete mesh;
    // A UV-mapped triangle enters the same Assimp postprocess and ConvertMesh
    // path as FBX. Check the actual dP/dv, not Assimp's reported bitangent.
    {
        std::ofstream obj(path);
        obj << "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
               "vt 0 0\nvt 1 0\nvt 0 1\nvn 0 0 1\n"
               "f 1/1/1 2/2/1 3/3/1\n";
    }
    auto tangentCheck = [&](bool flip) {
        UFbxImporter::LoadOptions options; options.flipUV = flip;
        auto result = UFbxImporter::Load(path, options);
        bool ok = result.size() == 1 && result[0]->indices.size() == 3;
        if (ok) {
            const auto& mesh = *result[0];
            const auto& a = mesh.vertices[mesh.indices[0]];
            const auto& b = mesh.vertices[mesh.indices[1]];
            const auto& c = mesh.vertices[mesh.indices[2]];
            const glm::vec3 e1=b.position-a.position, e2=c.position-a.position;
            const glm::vec2 d1=b.uv-a.uv, d2=c.uv-a.uv;
            const float det=d1.x*d2.y-d1.y*d2.x;
            if (std::abs(det)<1e-6f) ok=false;
            else {
                const glm::vec3 expectedT=glm::normalize((e1*d2.y-e2*d1.y)/det);
                const glm::vec3 expectedB=glm::normalize((e2*d1.x-e1*d2.x)/det);
                for (const auto& vertex : mesh.vertices) {
                    const glm::vec3 t(vertex.tangent);
                    const glm::vec3 bitangent=glm::cross(glm::normalize(vertex.normal),t)*vertex.tangent.w;
                    if (glm::dot(t,expectedT) <= .999f || glm::dot(bitangent,expectedB) <= .999f)
                        std::printf("Assimp flipUV=%d tangent dot=%.6f bitangent dot=%.6f w=%.1f\n", flip, glm::dot(t,expectedT), glm::dot(bitangent,expectedB), vertex.tangent.w);
                    ok = ok && glm::dot(t,expectedT) > .999f && glm::dot(bitangent,expectedB) > .999f;
                }
            }
        }
        for (UMesh* mesh : result) delete mesh;
        return ok;
    };
    const bool unflippedTangent = tangentCheck(false), flippedTangent = tangentCheck(true);
    std::printf("[%s] Assimp tangent handedness follows UV derivatives with flipUV off and on\n",
                unflippedTangent && flippedTangent ? "PASS" : "FAIL");
    std::remove(path);
    std::remove(materialPath);
    std::printf("[%s] Assimp conversion finalizes geometry exactly once\n",
                passed ? "PASS" : "FAIL");
    std::printf("[%s] Partial Assimp PBR keys keep missing fields at their PBR defaults\n", importedPbr ? "PASS" : "FAIL");
    return CheckAssimpSpecular() && passed && importedPbr && unflippedTangent && flippedTangent ? 0 : 1;
}

class FHardwareRasterSelfTestApp final : public Engine
{
public:
    int RunGates(const std::string& outputPath)
    {
        glfwHideWindow(window_);

        int passed = 0;
        int failed = 0;
        auto check = [&](const char* label, bool result)
        {
            std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
            result ? ++passed : ++failed;
        };

        bool initialErrorsCleared = false;
        for (int attempt = 0; attempt < 16; ++attempt)
            if (glGetError() == GL_NO_ERROR)
            {
                initialErrorsCleared = true;
                break;
            }
        check("initial OpenGL error drain is bounded", initialErrorsCleared);

        FRHIMeshUploadAdapter uploadAdapter;
        UGPUMeshCache meshCache(uploadAdapter);
        UHardwareGBuffer gbuffer;
        UHardwareRasterizer rasterizer;
        std::string diagnostic;
        check("hardware raster shaders compile and link",
              rasterizer.Init(ContextGeneration(), &diagnostic));
        if (!diagnostic.empty()) std::fprintf(stderr, "%s\n", diagnostic.c_str());

        std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(0.75f)));
        FRenderScene scene;
        scene.camera.nearDistance = 0.1f;
        scene.camera.left = -0.1f;
        scene.camera.rightPlane = 0.1f;
        scene.camera.bottom = -0.1f;
        scene.camera.top = 0.1f;

        Material farMaterial;
        farMaterial.baseColor = glm::vec3(0.1f, 0.2f, 0.9f);
        Material frontMaterial;
        frontMaterial.baseColor = glm::vec3(0.9f, 0.2f, 0.1f);

        frontMaterial.roughness = 0.20000000f;

        Material sideMaterial;
        sideMaterial.baseColor = glm::vec3(0.1f, 0.8f, 0.2f);

        auto instance = [&](const glm::vec3& position, const Material& material,
                            std::uint32_t objectIdentity, std::uint32_t materialIdentity)
        {
            FRenderMeshInstance result;
            result.mesh = cube.get();
            result.modelTransform = glm::translate(glm::mat4(1.0f), position);
            result.normalTransform = glm::mat3(1.0f);
            FResolvedRenderMaterial resolved = ResolveRenderMaterial(material);
            result.materialOverride = resolved;
            result.materialOverrideIdentity = materialIdentity;
            result.uvTiling = glm::vec2(1.0f);
            result.shadingModel = ERenderShadingModel::Phong;
            result.objectIdentity = objectIdentity;
            return result;
        };

        scene.meshes.push_back(instance(glm::vec3(0.0f, 0.0f, -8.0f), farMaterial, 1, 11));
        check("64x64 G-buffer allocation", gbuffer.Resize(64, 64, ContextGeneration()));
        check("64x64 G-buffer is complete", gbuffer.IsComplete());
        check("far cube geometry draw", rasterizer.RenderGeometry(
            scene, meshCache, gbuffer, ContextGeneration(), &diagnostic));

        float farDepth = 1.0f;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadPixels(32, 32, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &farDepth);

        scene.meshes.push_back(instance(glm::vec3(0.0f, 0.0f, -5.0f), frontMaterial, 2, 22));
        FRenderMeshInstance side = instance(
            glm::vec3(2.2f, 0.0f, -6.0f), sideMaterial, 3, 33);
        side.modelTransform = side.modelTransform *
            glm::scale(glm::mat4(1.0f), glm::vec3(-0.7f, 1.2f, 0.8f));
        side.normalTransform = glm::transpose(glm::inverse(glm::mat3(side.modelTransform)));
        scene.meshes.push_back(std::move(side));
        meshCache.BeginFrame();

        GLuint sentinelTextures[2] = {};
        GLuint sentinelVAO = 0;
        GLuint sentinelBuffer = 0;
        glGenTextures(2, sentinelTextures);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, sentinelTextures[0]);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, sentinelTextures[1]);
        glGenVertexArrays(1, &sentinelVAO);
        glBindVertexArray(sentinelVAO);
        glGenBuffers(1, &sentinelBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, sentinelBuffer);
        glEnableVertexAttribArray(3); glVertexAttribDivisor(3, 7);
        glDisableVertexAttribArray(4); glVertexAttribDivisor(4, 5);
        glViewport(3, 4, 17, 19);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_FALSE);
        glFrontFace(GL_CW);
        glEnablei(GL_BLEND, 0);
        glDisablei(GL_BLEND, 1);
        glEnable(GL_SCISSOR_TEST);
        glScissor(7, 8, 1, 1);
        glColorMaski(0, GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
        glColorMaski(1, GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
        glDepthRange(0.2, 0.8);
        glPolygonMode(GL_FRONT, GL_LINE);
        glPolygonMode(GL_BACK, GL_POINT);

        FRenderScene emptyScene;
        check("empty scene clears under hostile caller state", rasterizer.RenderGeometry(
            emptyScene, meshCache, gbuffer, ContextGeneration(), &diagnostic));
        float emptyCoverage = -1.0f;
        float emptyDepth = -1.0f;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::PositionCoverage)));
        glReadPixels(32, 32, 1, 1, GL_ALPHA, GL_FLOAT, &emptyCoverage);
        glReadPixels(32, 32, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &emptyDepth);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        check("hostile-state empty clear writes neutral coverage and depth",
              emptyCoverage == 0.0f && emptyDepth == 1.0f);

        check("overlap and transformed cube geometry draw", rasterizer.RenderGeometry(
            scene, meshCache, gbuffer, ContextGeneration(), &diagnostic));

        GLint restoredViewport[4] = {};
        GLint restoredVAO = 0;
        GLint restoredBuffer = 0;
        GLint restoredActiveTexture = 0;
        GLint restoredActiveBinding = 0;
        GLint restoredUnitZeroBinding = 0;
        GLint restoredDepthFunction = 0;
        GLint restoredFrontFace = 0;
        GLint restoredScissor[4] = {};
        GLint restoredPolygonMode[2] = {};
        GLboolean restoredColorMasks[2][4] = {};
        GLdouble restoredDepthRange[2] = {};
        GLboolean restoredDepthMask = GL_TRUE;
        GLint attribute3Enabled = 0, attribute3Divisor = 0, attribute4Enabled = 0, attribute4Divisor = 0;
        glGetVertexAttribiv(3, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribute3Enabled);
        glGetVertexAttribiv(3, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &attribute3Divisor);
        glGetVertexAttribiv(4, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribute4Enabled);
        glGetVertexAttribiv(4, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &attribute4Divisor);
        glGetIntegerv(GL_VIEWPORT, restoredViewport);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &restoredVAO);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &restoredBuffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &restoredActiveTexture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &restoredActiveBinding);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &restoredUnitZeroBinding);
        glActiveTexture(GL_TEXTURE3);
        glGetIntegerv(GL_DEPTH_FUNC, &restoredDepthFunction);
        glGetIntegerv(GL_FRONT_FACE, &restoredFrontFace);
        glGetIntegerv(GL_SCISSOR_BOX, restoredScissor);
        glGetIntegerv(GL_POLYGON_MODE, restoredPolygonMode);
        glGetBooleani_v(GL_COLOR_WRITEMASK, 0, restoredColorMasks[0]);
        glGetBooleani_v(GL_COLOR_WRITEMASK, 1, restoredColorMasks[1]);
        glGetDoublev(GL_DEPTH_RANGE, restoredDepthRange);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &restoredDepthMask);
        check("geometry pass restores caller OpenGL state",
              restoredViewport[0] == 3 && restoredViewport[1] == 4 &&
              restoredViewport[2] == 17 && restoredViewport[3] == 19 &&
              restoredVAO == static_cast<GLint>(sentinelVAO) &&
              attribute3Enabled == GL_TRUE && attribute3Divisor == 7 &&
              attribute4Enabled == GL_FALSE && attribute4Divisor == 5 &&
              restoredBuffer == static_cast<GLint>(sentinelBuffer) &&
              restoredActiveTexture == GL_TEXTURE3 &&
              restoredActiveBinding == static_cast<GLint>(sentinelTextures[1]) &&
              restoredUnitZeroBinding == static_cast<GLint>(sentinelTextures[0]) &&
              restoredDepthFunction == GL_GREATER && restoredFrontFace == GL_CW &&
              restoredDepthMask == GL_FALSE && !glIsEnabled(GL_DEPTH_TEST) &&
              glIsEnabled(GL_CULL_FACE) && glIsEnabledi(GL_BLEND, 0) &&
              !glIsEnabledi(GL_BLEND, 1) &&
              glIsEnabled(GL_SCISSOR_TEST) &&
              restoredScissor[0] == 7 && restoredScissor[1] == 8 &&
              restoredScissor[2] == 1 && restoredScissor[3] == 1 &&
              restoredPolygonMode[0] == GL_LINE && restoredPolygonMode[1] == GL_POINT &&
              restoredColorMasks[0][0] == GL_FALSE && restoredColorMasks[0][1] == GL_TRUE &&
              restoredColorMasks[0][2] == GL_FALSE && restoredColorMasks[0][3] == GL_TRUE &&
              restoredColorMasks[1][0] == GL_TRUE && restoredColorMasks[1][1] == GL_FALSE &&
              restoredColorMasks[1][2] == GL_TRUE && restoredColorMasks[1][3] == GL_FALSE &&
              std::fabs(restoredDepthRange[0] - 0.2) < 0.000001 &&
              std::fabs(restoredDepthRange[1] - 0.8) < 0.000001);

        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glDeleteBuffers(1, &sentinelBuffer);
        glDeleteVertexArrays(1, &sentinelVAO);
        glDeleteTextures(2, sentinelTextures);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        for (GLuint drawBuffer = 0; drawBuffer < 8; ++drawBuffer)
        {
            glDisablei(GL_BLEND, drawBuffer);
            glColorMaski(drawBuffer, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        }
        glDisable(GL_SCISSOR_TEST);
        glDepthRange(0.0, 1.0);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glFrontFace(GL_CCW);

        std::vector<float> positions(64 * 64 * 4);
        std::vector<float> geometricNormals(64 * 64 * 4);
        std::vector<float> shadingNormals(64 * 64 * 4);
        std::vector<float> albedo(64 * 64 * 4);
        std::vector<float> specular(64 * 64 * 4);
        std::vector<float> depth(64 * 64);
        std::vector<std::uint32_t> identities(64 * 64 * 2);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::PositionCoverage)));
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, positions.data());
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::GeometricNormal)));
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, geometricNormals.data());
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::ShadingNormal)));
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, shadingNormals.data());
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::BaseColorRoughness)));
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, albedo.data());
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::MaterialProperties)));
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, specular.data());
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::Identity)));
        glReadPixels(0, 0, 64, 64, GL_RG_INTEGER, GL_UNSIGNED_INT, identities.data());
        glReadPixels(0, 0, 64, 64, GL_DEPTH_COMPONENT, GL_FLOAT, depth.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);

        const std::size_t center = 32u * 64u + 32u;
        const std::size_t corner = 0;
        check("center pixel is covered", positions[center * 4 + 3] > 0.5f);
        check("corner pixel remains invalid", positions[corner * 4 + 3] == 0.0f &&
              identities[corner * 2] == 0u && identities[corner * 2 + 1] == 0u);
        const glm::vec3 centerNormal(geometricNormals[center * 4],
                                     geometricNormals[center * 4 + 1],
                                     geometricNormals[center * 4 + 2]);
        check("center normal is finite and normalized",
              std::isfinite(centerNormal.x) && std::isfinite(centerNormal.y) &&
              std::isfinite(centerNormal.z) &&
              std::fabs(glm::length(centerNormal) - 1.0f) < 0.02f);
        check("center depth is in range", depth[center] > 0.0f && depth[center] < 1.0f);
        check("front cube wins overlap depth", identities[center * 2] == 2u &&
              depth[center] < farDepth);
        const auto frontPhong = ToPhong(frontMaterial);
        check("textureless material fields survive the G-buffer",
              identities[center * 2 + 1] == 22u &&
              std::fabs(albedo[center * 4] - 0.9f) < 0.002f &&
              std::fabs(albedo[center * 4 + 1] - 0.2f) < 0.002f &&
              std::fabs(albedo[center * 4 + 3] - 48.0f) < 0.02f &&
              std::fabs(specular[center * 4] - frontPhong.ks.x * frontPhong.microOcclusion) < 0.002f &&
              std::fabs(specular[center * 4 + 3] - PhongMirrorFactor(frontPhong)) < 0.002f &&
              std::fabs(geometricNormals[center * 4 + 3] - frontPhong.ka.r) < 0.002f &&
              std::fabs(shadingNormals[center * 4 + 3] - frontPhong.ka.g) < 0.002f);

        bool foundSideCube = false;
        bool sideNormalValid = false;
        for (std::size_t pixel = 0; pixel < 64u * 64u; ++pixel)
            if (identities[pixel * 2] == 3u)
            {
                foundSideCube = true;
                const glm::vec3 normal(shadingNormals[pixel * 4],
                                       shadingNormals[pixel * 4 + 1],
                                       shadingNormals[pixel * 4 + 2]);
                sideNormalValid = sideNormalValid ||
                    (std::isfinite(normal.x) && std::isfinite(normal.y) &&
                     std::isfinite(normal.z) &&
                     std::fabs(glm::length(normal) - 1.0f) < 0.02f);
            }
        check("mirrored nonuniform cube covers a distinct region", foundSideCube && sideNormalValid);
        check("shared source mesh uploads once", meshCache.Stats().uploads == 1u &&
              meshCache.Stats().reuploads == 0u && meshCache.Stats().residentResources == 1u);

        {
            std::ofstream ppm(outputPath, std::ios::binary);
            ppm << "P6\n64 64\n255\n";
            for (int y = 63; y >= 0; --y)
                for (int x = 0; x < 64; ++x)
                {
                    const std::size_t pixel = static_cast<std::size_t>(y * 64 + x) * 4;
                    const unsigned char rgb[3] = {
                        static_cast<unsigned char>(glm::clamp(albedo[pixel], 0.0f, 1.0f) * 255.0f),
                        static_cast<unsigned char>(glm::clamp(albedo[pixel + 1], 0.0f, 1.0f) * 255.0f),
                        static_cast<unsigned char>(glm::clamp(albedo[pixel + 2], 0.0f, 1.0f) * 255.0f),
                    };
                    ppm.write(reinterpret_cast<const char*>(rgb), 3);
                }
            check("meaningful PPM output written", static_cast<bool>(ppm));
        }

        UMesh invalidMesh;
        invalidMesh.vertices.push_back({glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f),
                                        glm::vec2(0.0f)});
        invalidMesh.indices = {0u, 1u, 2u};
        FRenderScene emptyAndInvalidScene;
        FRenderMeshInstance invalidInstance;
        invalidInstance.mesh = &invalidMesh;
        emptyAndInvalidScene.meshes.push_back(invalidInstance);
        const std::uint64_t uploadsBeforeInvalid = meshCache.Stats().uploads;
        check("empty and invalid meshes skip without GL errors",
              rasterizer.RenderGeometry(emptyAndInvalidScene, meshCache, gbuffer,
                                        ContextGeneration(), &diagnostic) &&
              meshCache.Stats().uploads == uploadsBeforeInvalid &&
              glGetError() == GL_NO_ERROR);

        const std::uint64_t beforeResizeRevision = gbuffer.ResourceRevision();
        check("invalid resize fails without disturbing live resources",
              !gbuffer.Resize(0, 48, ContextGeneration()) && gbuffer.IsComplete() &&
              gbuffer.Width() == 64 && gbuffer.Height() == 64 &&
              gbuffer.ResourceRevision() == beforeResizeRevision);
        check("resize to 80x48 succeeds", gbuffer.Resize(80, 48, ContextGeneration()) &&
              gbuffer.IsComplete() && gbuffer.Width() == 80 && gbuffer.Height() == 48);
        check("resize back to 64x64 succeeds", gbuffer.Resize(64, 64, ContextGeneration()) &&
              gbuffer.IsComplete() && gbuffer.Width() == 64 && gbuffer.Height() == 64);
        check("resize owns one bounded attachment set", gbuffer.OwnedTextureCount() == 9u &&
              gbuffer.ResourceRevision() == beforeResizeRevision + 2u);
        check("idempotent resize keeps resources", gbuffer.Resize(64, 64, ContextGeneration()) &&
              gbuffer.ResourceRevision() == beforeResizeRevision + 2u);
        {
            FOpenGLDevice pooledDevice(ContextGeneration());
            UHardwareGBuffer pooled;
            std::unique_ptr<FRHITexture> colors[8]; FRHITexture* colorPointers[8]{};
            for (unsigned i=0;i<8;++i) { colors[i]=pooledDevice.CreateTexture(UHardwareGBuffer::PooledColorDesc(i,8,8)); colorPointers[i]=colors[i].get(); }
            auto depthTexture=pooledDevice.CreateTexture(UHardwareGBuffer::PooledDepthDesc(8,8));
            const bool bound=pooled.BindPooled(colorPointers,depthTexture.get(),8,8,ContextGeneration(),pooledDevice);
            const auto identity=pooled.ResourceIdentity(), revision=pooled.ResourceRevision();
            GLint maximum=0; glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maximum);
            check("oversized resize preserves borrowed G-buffer", bound && !pooled.Resize(maximum+1,8,ContextGeneration()) &&
                pooled.IsComplete() && pooled.Width()==8 && pooled.Height()==8 && pooled.ResourceIdentity()==identity &&
                pooled.ResourceRevision()==revision && pooled.ColorTexture(0)==colors[0].get() && pooled.DepthTexture()==depthTexture.get());
            pooled.Release();
        }
        check("no unexpected OpenGL error", glGetError() == GL_NO_ERROR);

        std::printf("    probes: farDepth=%.6f frontDepth=%.6f centerNormal=(%.3f,%.3f,%.3f)\n",
                    farDepth, depth[center], centerNormal.x, centerNormal.y, centerNormal.z);

        const GLuint oldVertexBuffer = cube->RenderData()->vertexBuffer->NativeHandle();
        const GLuint oldIndexBuffer = cube->RenderData()->indexBuffer->NativeHandle();
        const GLuint oldProgram = TestRasterProgram(rasterizer);
        const GLuint oldDepthTexture = gbuffer.DepthTexture()->NativeHandle();
        GLuint oldColorTextures[8] = {};
        for (unsigned semantic = 0; semantic < 8; ++semantic)
            oldColorTextures[semantic] = gbuffer.ColorTexture(semantic)->NativeHandle();

        const std::uint64_t recreatedGeneration = ContextGeneration() + 100;
        const std::uint64_t originalGeneration = ContextGeneration();
        const std::uint64_t revisionBeforeMismatch = gbuffer.ResourceRevision();
        check("mismatched caller generation is rejected without mutation",
              !gbuffer.Resize(64, 64, recreatedGeneration) &&
              !rasterizer.Init(recreatedGeneration, &diagnostic) &&
              !rasterizer.RenderGeometry(scene, meshCache, gbuffer,
                                         recreatedGeneration, &diagnostic) &&
              gbuffer.ResourceRevision() == revisionBeforeMismatch &&
              gbuffer.ContextGeneration() == originalGeneration &&
              rasterizer.ContextGeneration() == originalGeneration &&
              meshCache.Stats().abandons == 0u);
        SetActiveRenderTargetContextGeneration(recreatedGeneration);
        check("generation transition allocates a fresh G-buffer",
              gbuffer.Resize(64, 64, recreatedGeneration) &&
              gbuffer.ContextGeneration() == recreatedGeneration &&
              gbuffer.DepthTexture()->NativeHandle() != oldDepthTexture);
        bool oldColorTexturesSurvive = true;
        for (GLuint texture : oldColorTextures)
            oldColorTexturesSurvive = oldColorTexturesSurvive && glIsTexture(texture);
        check("generation transition abandons stale program and mesh names",
              rasterizer.RenderGeometry(scene, meshCache, gbuffer,
                                        recreatedGeneration, &diagnostic) &&
              rasterizer.ContextGeneration() == recreatedGeneration &&
              TestRasterProgram(rasterizer) != oldProgram &&
              meshCache.Stats().abandons == 1u &&
              glIsProgram(oldProgram) &&
              glIsBuffer(oldVertexBuffer) &&
              glIsBuffer(oldIndexBuffer) &&
              glIsTexture(oldDepthTexture) &&
              oldColorTexturesSurvive);

        glDeleteProgram(oldProgram);
        glDeleteBuffers(1, &oldIndexBuffer);
        glDeleteBuffers(1, &oldVertexBuffer);
        glDeleteTextures(8, oldColorTextures);
        glDeleteTextures(1, &oldDepthTexture);

        const GLuint currentProgram = TestRasterProgram(rasterizer);
        const GLuint currentDepthTexture = gbuffer.DepthTexture()->NativeHandle();
        GLuint currentColorTextures[8] = {};
        for (unsigned semantic = 0; semantic < 8; ++semantic)
            currentColorTextures[semantic] = gbuffer.ColorTexture(semantic)->NativeHandle();
        const GLuint currentVertexBuffer = cube->RenderData()->vertexBuffer->NativeHandle();
        const GLuint currentIndexBuffer = cube->RenderData()->indexBuffer->NativeHandle();
        FOpenGLDevice currentMeshDevice(recreatedGeneration);
        meshCache.SetDevice(&currentMeshDevice);
        SetActiveRenderTargetContextGeneration(recreatedGeneration);
        meshCache.Clear();
        gbuffer.Release();
        rasterizer.Shutdown();
        bool currentColorTexturesDeleted = true;
        for (GLuint texture : currentColorTextures)
            currentColorTexturesDeleted = currentColorTexturesDeleted && !glIsTexture(texture);
        check("same-generation shutdown deletes current GL resources",
              !glIsProgram(currentProgram) &&
              !glIsTexture(currentDepthTexture) && currentColorTexturesDeleted &&
              !glIsBuffer(currentVertexBuffer) &&
              !glIsBuffer(currentIndexBuffer));
        meshCache.SetDevice(nullptr);
        std::unique_ptr<UMesh> retryMesh(UMesh::GenerateCube(glm::vec3(0.5f)));
        bool rejectedWithoutDevice = false;
        try { meshCache.Acquire(*retryMesh, recreatedGeneration); }
        catch (const std::exception&) { rejectedWithoutDevice = true; }
        FRenderScene retryScene = scene;
        for (auto& item : retryScene.meshes) item.mesh = retryMesh.get();
        const bool retryOK = gbuffer.Resize(64, 64, recreatedGeneration) &&
            rasterizer.RenderGeometry(retryScene, meshCache, gbuffer, recreatedGeneration, &diagnostic);
        check("shutdown detaches mesh device and subsequent render retries safely",
              rejectedWithoutDevice && retryOK && retryMesh->RenderData());
        meshCache.Clear();
        gbuffer.Release();
        rasterizer.Shutdown();
        {
            FOpenGLDevice externalDevice(recreatedGeneration);
            meshCache.SetDevice(&externalDevice);
            const bool rejectedStale = !rasterizer.RenderDepthPrePass(
                scene, meshCache, gbuffer, recreatedGeneration + 1, &diagnostic);
            std::unique_ptr<UMesh> afterRejection(UMesh::GenerateCube(glm::vec3(0.4f)));
            bool uploadAfterRejection = false;
            try { uploadAfterRejection = meshCache.Acquire(*afterRejection, recreatedGeneration).indexCount != 0; }
            catch (const std::exception&) {}
            const bool rendered = gbuffer.Resize(64, 64, recreatedGeneration) &&
                rasterizer.RenderGeometry(scene, meshCache, gbuffer, recreatedGeneration, &diagnostic);
            std::unique_ptr<UMesh> afterRender(UMesh::GenerateCube(glm::vec3(0.3f)));
            bool uploadAfterRender = false;
            try { uploadAfterRender = meshCache.Acquire(*afterRender, recreatedGeneration).indexCount != 0; }
            catch (const std::exception&) {}
            check("caller mesh device survives rejected and successful owned-device calls",
                  rejectedStale && uploadAfterRejection && rendered && uploadAfterRender);
            meshCache.Clear();
            meshCache.SetDevice(nullptr);
            gbuffer.Release();
            rasterizer.Shutdown();
        }
        SetActiveRenderTargetContextGeneration(originalGeneration);
        std::printf("=== hardware raster gates: %d passed, %d failed ===\n", passed, failed);
        return failed == 0 ? 0 : 1;
    }
};

static int RunHardwareRasterGates(const std::string& outputPath)
{
    FHardwareRasterSelfTestApp app;
    if (!app.Init(64, 64, "Hardware Raster Self-Test")) return 2;
    return app.RunGates(outputPath);
}

static std::unique_ptr<UWorld> LoadRenderParityFixture()
{
    const char* candidates[] = {
        "Test/Fixtures/RenderParityScene.world",
        "../Test/Fixtures/RenderParityScene.world",
        "../../Test/Fixtures/RenderParityScene.world",
    };
    for (const char* path : candidates)
        if (UWorld* world = FWorldSerializer::LoadFromFile(path))
            return std::unique_ptr<UWorld>(world);
    return nullptr;
}

static float LuminanceAt(const std::vector<float>& image, int width, int x, int y)
{
    const std::size_t i = static_cast<std::size_t>(y * width + x) * 3u;
    return image[i] * 0.2126f + image[i + 1] * 0.7152f + image[i + 2] * 0.0722f;
}

static double FloatImageAbsDifference(const std::vector<float>& a,
                                      const std::vector<float>& b)
{
    if (a.size() != b.size()) return -1.0;
    double difference = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
        difference += std::fabs(static_cast<double>(a[i] - b[i]));
    return difference;
}

class FLegacyRasterBaselineApp final : public Engine
{
public:
    void Hide() { glfwHideWindow(window_); }
};

// Baseline-only path used before the normal executor cutover. It records
// semantic probes from the compatibility CPU rasterizer; no golden image is
// checked in because edge rules legitimately vary between CPU and OpenGL.
static int RunRasterLightingLegacyBaseline()
{
    FLegacyRasterBaselineApp app;
    if (!app.Init(64, 64, "Legacy Raster Baseline")) return 2;
    app.Hide();
    std::unique_ptr<UWorld> world = LoadRenderParityFixture();
    if (!world)
    {
        std::fprintf(stderr, "RenderParityScene.world not found\n");
        return 2;
    }
    ACamera& camera = world->GetCamera();
    camera.SetOrientation(camera.yaw, camera.pitch);
    camera.SetFOV(camera.fov, 1.0f);
    FRenderScene scene = ExtractRenderScene(*world, camera);
    std::printf("fixture actors=%zu meshes=%zu lights=%zu\n",
        world->GetScene().Actors.size(), scene.meshes.size(), scene.pointLights.size());
    URenderer renderer;
    renderer.multithread = false;
    FRenderShowFlag flags;
    flags.ambientStrength = 1.0f;

    std::vector<float> images[3];
    for (int mode = 0; mode < 3; ++mode)
    {
        flags.shading = static_cast<EShadingModel>(mode);
        images[mode] = renderer.RasterShadedLegacyOutput(scene, 64, 64, flags, nullptr);
    }
    FRenderScene oneLight = scene;
    if (oneLight.pointLights.size() > 1) oneLight.pointLights.resize(1);
    flags.shading = EShadingModel::Phong;
    const std::vector<float> one = renderer.RasterShadedLegacyOutput(
        oneLight, 64, 64, flags, nullptr);
    const std::vector<float> two = renderer.RasterShadedLegacyOutput(
        scene, 64, 64, flags, nullptr);
    flags.depthView = true;
    const std::vector<float> depth = renderer.RasterShadedLegacyOutput(
        scene, 64, 64, flags, nullptr);

    Material checker;
    checker.baseColor = glm::vec3(1.0f);


    checker.texWidth = 2;
    checker.texHeight = 2;
    checker.texChannels = 3;
    checker.diffuseTexPath = "baseline://checker";
    checker.texData = {
        255, 255, 255, 20, 20, 20,
        20, 20, 20, 255, 255, 255,
    };
    FResolvedRenderMaterial checkerResolved;
    checkerResolved.source = &checker;
    checkerResolved.baseColor = checker.baseColor;
    FRenderScene checkerScene = scene;
    checkerScene.meshes.front().materialOverride = checkerResolved;
    checkerScene.meshes.front().uvTiling = glm::vec2(2.0f);
    flags.depthView = false;
    flags.shading = EShadingModel::Phong;
    checker.wrapMode = EWrapMode::Repeat;
    const std::vector<float> checkerRepeat = renderer.RasterShadedLegacyOutput(
        checkerScene, 64, 64, flags, nullptr);
    checker.wrapMode = EWrapMode::Clamp;
    const std::vector<float> checkerClamp = renderer.RasterShadedLegacyOutput(
        checkerScene, 64, 64, flags, nullptr);

    FRenderScene alternateEnvironment = scene;
    alternateEnvironment.environment.horizon = glm::vec3(0.7f, 0.03f, 0.02f);
    alternateEnvironment.environment.zenith = glm::vec3(0.02f, 0.1f, 0.75f);
    alternateEnvironment.environment.exponent = 2.0f;
    const std::vector<float> proceduralOriginal = renderer.RasterShadedLegacyOutput(
        scene, 64, 64, flags, nullptr);
    const std::vector<float> proceduralAlternate = renderer.RasterShadedLegacyOutput(
        alternateEnvironment, 64, 64, flags, nullptr);

    const char* baselineHDRPath = "task8_legacy_baseline.tmp.hdr";
    {
        std::ofstream hdr(baselineHDRPath, std::ios::binary);
        hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
        const unsigned char rgbe[16] = {
            240, 20, 10, 129, 10, 220, 30, 129,
            15, 30, 240, 129, 210, 180, 20, 129,
        };
        hdr.write(reinterpret_cast<const char*>(rgbe), sizeof(rgbe));
    }
    USkyHDRI baselineSky;
    baselineSky.GetOrLoad(baselineHDRPath);
    const std::vector<float> hdri = renderer.RasterShadedLegacyOutput(
        scene, 64, 64, flags, &baselineSky);

    const int probes[][2] = {{32, 32}, {22, 31}, {42, 31}, {32, 45}, {2, 2}, {32, 61}};
    std::printf("=== legacy raster semantic baseline (64x64, gamma output) ===\n");
    for (int p = 0; p < 6; ++p)
    {
        const int x = probes[p][0], y = probes[p][1];
        std::printf("probe[%d]=(%d,%d) flat=%.6f gouraud=%.6f phong=%.6f one=%.6f two=%.6f depth=%.6f\n",
            p, x, y, LuminanceAt(images[0], 64, x, y),
            LuminanceAt(images[1], 64, x, y), LuminanceAt(images[2], 64, x, y),
            LuminanceAt(one, 64, x, y), LuminanceAt(two, 64, x, y),
            LuminanceAt(depth, 64, x, y));
    }
    std::printf("checker_repeat_vs_clamp_abs=%.6f\n",
        FloatImageAbsDifference(checkerRepeat, checkerClamp));
    std::printf("procedural_background_delta=%.6f procedural_geometry_delta=%.6f procedural_image_abs=%.6f\n",
        std::fabs(LuminanceAt(proceduralOriginal, 64, 2, 2) -
                  LuminanceAt(proceduralAlternate, 64, 2, 2)),
        std::fabs(LuminanceAt(proceduralOriginal, 64, 32, 32) -
                  LuminanceAt(proceduralAlternate, 64, 32, 32)),
        FloatImageAbsDifference(proceduralOriginal, proceduralAlternate));
    std::printf("hdri_background_delta=%.6f hdri_geometry_delta=%.6f hdri_image_abs=%.6f\n",
        std::fabs(LuminanceAt(proceduralOriginal, 64, 2, 2) -
                  LuminanceAt(hdri, 64, 2, 2)),
        std::fabs(LuminanceAt(proceduralOriginal, 64, 32, 32) -
                  LuminanceAt(hdri, 64, 32, 32)),
        FloatImageAbsDifference(proceduralOriginal, hdri));
    std::printf("depth_order center=%.6f right=%.6f sphere=%.6f background=%.6f\n",
        LuminanceAt(depth, 64, 32, 32), LuminanceAt(depth, 64, 42, 31),
        LuminanceAt(depth, 64, 32, 45), LuminanceAt(depth, 64, 2, 2));
    std::printf("row31_depth_transitions");
    bool previousCovered = LuminanceAt(depth, 64, 0, 31) > 0.0f;
    for (int x = 1; x < 64; ++x)
    {
        const bool covered = LuminanceAt(depth, 64, x, 31) > 0.0f;
        if (covered != previousCovered)
            std::printf(" x%d:%d", x, covered ? 1 : 0);
        previousCovered = covered;
    }
    std::printf("\n");
    baselineSky.Cleanup();
    std::remove(baselineHDRPath);
    return 0;
}

class FRasterLightingSelfTestApp final : public Engine
{
public:
    int RunGates(const std::string& outputPath)
    {
        glfwHideWindow(window_);
        int passed = 0, failed = 0;
        auto check = [&](const char* label, bool result)
        {
            std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
            result ? ++passed : ++failed;
        };

        std::unique_ptr<UMesh> sphere(UMesh::GenerateSphere(0.9f, 12, 8));
        Material material;
        material.baseColor = glm::vec3(0.25f, 0.4f, 0.85f);
        material.metallic = 0.5f;
        material.roughness = 0.21821789f;
        material.emissive = glm::vec3(0.01f, 0.005f, 0.02f);

        FRenderScene scene;
        scene.camera.nearDistance = 0.1f;
        scene.camera.left = -0.1f;
        scene.camera.rightPlane = 0.1f;
        scene.camera.bottom = -0.1f;
        scene.camera.top = 0.1f;
        scene.environment.horizon = glm::vec3(0.08f, 0.12f, 0.22f);
        scene.environment.zenith = glm::vec3(0.42f, 0.64f, 0.95f);
        scene.pointLights = {
            {glm::vec3(-3.0f, 4.0f, -3.0f), glm::vec3(0.9f, 0.75f, 0.6f)},
            {glm::vec3(3.0f, 1.0f, -4.0f), glm::vec3(0.2f, 0.35f, 0.7f)},
        };
        FRenderMeshInstance instance;
        instance.mesh = sphere.get();
        instance.modelTransform = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -6));
        instance.normalTransform = glm::mat3(1.0f);
        FResolvedRenderMaterial resolved = ResolveRenderMaterial(material);
        instance.materialOverride = resolved;
        instance.materialOverrideIdentity = 7;
        instance.objectIdentity = 9;
        scene.meshes.push_back(instance);

        FRHIMeshUploadAdapter adapter;
        UGPUMeshCache cache(adapter);
        UHardwareGBuffer gbuffer;
        UHardwareRasterizer rasterizer;
        FOpenGLDevice lightingDevice(ContextGeneration());
        URasterLightingPass lighting;
        UHybridPresentationPass presentation;
        FRenderQuality quality;
        std::string diagnostic;
        check("lighting shaders compile and link",
              lighting.Init(ContextGeneration(), lightingDevice, &diagnostic) &&
              presentation.Init(ContextGeneration(), lightingDevice, &diagnostic) &&
              presentation.Resize(64, 64, ContextGeneration(), &diagnostic));
        check("lighting G-buffer allocation",
              gbuffer.Resize(64, 64, ContextGeneration()));
        cache.BeginFrame();
        const bool preparedInitialEnvironment = lighting.PrepareEnvironment(
            scene, ContextGeneration(), &diagnostic);
        check("Phong geometry supplies deferred surface attributes",
              preparedInitialEnvironment && rasterizer.RenderGeometry(
                  scene, quality, cache, gbuffer, ContextGeneration(),
                  &diagnostic));
        cache.ReleaseUnused();
        auto renderLighting = [&](const FRenderScene& frameScene, const FRenderQuality& frameQuality) {
            return presentation.HDRResource() && TestRenderLighting(lighting, lightingDevice,
                frameScene, frameQuality, gbuffer, *presentation.HDRResource(), diagnostic);
        };
        check("Phong G-buffer shades into SceneColorHDR", renderLighting(scene, quality));
        FRenderScene outsideRadius = scene;
        const auto radiusCenterPosition = TestReadHDRPixel(*gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage), 32, 32);
        outsideRadius.pointLights.resize(1);
        outsideRadius.pointLights[0].worldPosition = glm::vec3(radiusCenterPosition) + glm::vec3(0, 0, 2.f);
        outsideRadius.pointLights[0].attenuationRadius = 2.f;
        const bool boundedLight = renderLighting(outsideRadius, quality);
        const auto radiusPixel = TestReadHDRPixel(*presentation.HDRResource(), 32, 32);
        FRenderScene noPointLight = scene; noPointLight.pointLights.clear();
        const bool noLight = renderLighting(noPointLight, quality);
        const auto noLightPixel = TestReadHDRPixel(*presentation.HDRResource(), 32, 32);
        check("point lighting at finite radius is zero", boundedLight && noLight && radiusPixel == noLightPixel);
        check("restore unbounded point lighting", renderLighting(scene, quality));

        glDrawBuffer(GL_NONE);
        glViewport(3, 4, 17, 19);
        glEnable(GL_RASTERIZER_DISCARD);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_NEVER, 1, 0xff);
        glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glEnable(GL_SAMPLE_COVERAGE);
        glEnable(GL_DITHER);
        glEnable(GL_PRIMITIVE_RESTART);
        glEnable(GL_DEPTH_CLAMP);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glEnable(GL_SCISSOR_TEST);
        glScissor(7, 8, 1, 1);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_FALSE);
        glEnable(GL_CULL_FACE);
        glEnable(GL_FRAMEBUFFER_SRGB);
        glDepthRange(0.2, 0.8);
        glPolygonMode(GL_FRONT, GL_LINE);
        glPolygonMode(GL_BACK, GL_POINT);
        glFrontFace(GL_CW);
        glEnablei(GL_BLEND, 0);
        glColorMaski(0, GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
        glEnablei(GL_BLEND, 1);
        glColorMaski(1, GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);

        // A previous frame has geometry at the center. An empty depth prepass
        // must clear it even when the caller left rasterizer discard enabled.
        GLint priorReadFramebuffer = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &priorReadFramebuffer);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        float beforeHostileClear[4] = {};
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_FLOAT, beforeHostileClear);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(priorReadFramebuffer));
        FRenderScene emptyScene;
        const bool hostilePrepassOK = rasterizer.RenderDepthPrePass(
            emptyScene, cache, gbuffer, ContextGeneration(), &diagnostic);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        float afterHostileClear[4] = {};
        float afterHostileDepth = 0.0f;
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_FLOAT, afterHostileClear);
        glReadPixels(32, 32, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &afterHostileDepth);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(priorReadFramebuffer));
        check("depth prepass clears stale G-buffer under hostile rasterizer discard",
              beforeHostileClear[3] > 0.5f && hostilePrepassOK &&
              afterHostileClear[3] == 0.0f && afterHostileDepth == 1.0f &&
              glIsEnabled(GL_RASTERIZER_DISCARD));
        const bool restoredHostileGeometry = rasterizer.RenderGeometry(
            scene, quality, cache, gbuffer, ContextGeneration(), &diagnostic);

        const bool hostileLightingOK = restoredHostileGeometry && renderLighting(scene, quality);
        const auto hostileLightingPixel = TestReadHDRPixel(*presentation.HDRResource(), 32, 32);

        GLint restoredLightingDrawBuffer = 0;
        GLint restoredLightingViewport[4] = {};
        GLint restoredLightingPolygon[2] = {};
        GLint restoredLightingFrontFace = 0;
        GLint restoredLightingScissor[4] = {};
        GLint restoredLightingDepthFunc = 0;
        GLdouble restoredLightingDepthRange[2] = {};
        GLboolean restoredLightingDepthMask = GL_TRUE;
        GLboolean restoredLightingMask[4] = {};
        GLboolean restoredLightingMaskOne[4] = {};
        glGetIntegerv(GL_DRAW_BUFFER0, &restoredLightingDrawBuffer);
        glGetIntegerv(GL_VIEWPORT, restoredLightingViewport);
        glGetIntegerv(GL_POLYGON_MODE, restoredLightingPolygon);
        glGetIntegerv(GL_FRONT_FACE, &restoredLightingFrontFace);
        glGetIntegerv(GL_SCISSOR_BOX, restoredLightingScissor);
        glGetIntegerv(GL_DEPTH_FUNC, &restoredLightingDepthFunc);
        glGetDoublev(GL_DEPTH_RANGE, restoredLightingDepthRange);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &restoredLightingDepthMask);
        glGetBooleani_v(GL_COLOR_WRITEMASK, 0, restoredLightingMask);
        glGetBooleani_v(GL_COLOR_WRITEMASK, 1, restoredLightingMaskOne);
        const bool hostileStateRestored =
            restoredLightingDrawBuffer == GL_NONE &&
            restoredLightingViewport[0] == 3 && restoredLightingViewport[1] == 4 &&
            restoredLightingViewport[2] == 17 && restoredLightingViewport[3] == 19 &&
            restoredLightingPolygon[0] == GL_LINE &&
            restoredLightingPolygon[1] == GL_POINT &&
            restoredLightingFrontFace == GL_CW &&
            restoredLightingScissor[0] == 7 && restoredLightingScissor[1] == 8 &&
            restoredLightingScissor[2] == 1 && restoredLightingScissor[3] == 1 &&
            restoredLightingDepthFunc == GL_GREATER &&
            restoredLightingDepthMask == GL_FALSE &&
            std::fabs(restoredLightingDepthRange[0] - 0.2) < 0.000001 &&
            std::fabs(restoredLightingDepthRange[1] - 0.8) < 0.000001 &&
            restoredLightingMask[0] == GL_FALSE && restoredLightingMask[1] == GL_TRUE &&
            restoredLightingMask[2] == GL_FALSE && restoredLightingMask[3] == GL_TRUE &&
            restoredLightingMaskOne[0] == GL_TRUE &&
            restoredLightingMaskOne[1] == GL_FALSE &&
            restoredLightingMaskOne[2] == GL_TRUE &&
            restoredLightingMaskOne[3] == GL_FALSE &&
            glIsEnabled(GL_RASTERIZER_DISCARD) && glIsEnabled(GL_STENCIL_TEST) &&
            glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE) && glIsEnabled(GL_SAMPLE_COVERAGE) &&
            glIsEnabled(GL_DITHER) && glIsEnabled(GL_PRIMITIVE_RESTART) &&
            glIsEnabled(GL_DEPTH_CLAMP) && glIsEnabled(GL_POLYGON_OFFSET_FILL) &&
            glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_DEPTH_TEST) &&
            glIsEnabled(GL_CULL_FACE) && glIsEnabled(GL_FRAMEBUFFER_SRGB) &&
            glIsEnabledi(GL_BLEND, 0) && glIsEnabledi(GL_BLEND, 1);
        check("lighting pass survives hostile state and restores it exactly",
              hostileLightingOK && hostileLightingPixel[3] > 0.5f &&
              hostileLightingPixel[0] + hostileLightingPixel[1] +
                  hostileLightingPixel[2] > 0.01f && hostileStateRestored);

        FRenderTarget target = FRenderTarget::DefaultFramebuffer(
            64, 64, ContextGeneration());
        check("default target binds", target.Begin());
        GLint beforePresentationFramebuffer = 0;
        GLint beforePresentationReadFramebuffer = 0;
        GLint beforePresentationViewport[4] = {};
        GLint beforePresentationProgram = 0;
        GLint beforePresentationVAO = 0;
        GLint beforePresentationActiveTexture = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &beforePresentationFramebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &beforePresentationReadFramebuffer);
        glGetIntegerv(GL_VIEWPORT, beforePresentationViewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &beforePresentationProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &beforePresentationVAO);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &beforePresentationActiveTexture);
        const bool hostilePresentationOK =
            presentation.Present(*presentation.HDRResource(), target, quality, 64, 64, &diagnostic);
        std::vector<unsigned char> pixels(64u * 64u * 3u);
        glReadPixels(0, 0, 64, 64, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
        GLint restoredPresentDrawBuffer = 0;
        GLint restoredPresentationFramebuffer = 0;
        GLint restoredPresentationReadFramebuffer = 0;
        GLint restoredPresentationViewport[4] = {};
        GLint restoredPresentationProgram = 0;
        GLint restoredPresentationVAO = 0;
        GLint restoredPresentationActiveTexture = 0;
        glGetIntegerv(GL_DRAW_BUFFER0, &restoredPresentDrawBuffer);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &restoredPresentationFramebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &restoredPresentationReadFramebuffer);
        glGetIntegerv(GL_VIEWPORT, restoredPresentationViewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &restoredPresentationProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &restoredPresentationVAO);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &restoredPresentationActiveTexture);
        check("HDR presentation restores caller GL state",
              hostilePresentationOK && restoredPresentDrawBuffer == GL_NONE &&
              restoredPresentationFramebuffer == beforePresentationFramebuffer &&
              restoredPresentationReadFramebuffer == beforePresentationReadFramebuffer &&
              std::equal(std::begin(restoredPresentationViewport),
                         std::end(restoredPresentationViewport),
                         std::begin(beforePresentationViewport)) &&
              restoredPresentationProgram == beforePresentationProgram &&
              restoredPresentationVAO == beforePresentationVAO &&
              restoredPresentationActiveTexture == beforePresentationActiveTexture &&
              glIsEnabled(GL_RASTERIZER_DISCARD) && glIsEnabled(GL_STENCIL_TEST) &&
              glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_DEPTH_TEST) &&
              glIsEnabled(GL_CULL_FACE) && glIsEnabled(GL_FRAMEBUFFER_SRGB));
        target.End();

        glDrawBuffer(GL_BACK);
        glViewport(0, 0, 64, 64);
        glDisable(GL_RASTERIZER_DISCARD);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glDisable(GL_SAMPLE_COVERAGE);
        glEnable(GL_DITHER);
        glDisable(GL_PRIMITIVE_RESTART);
        glDisable(GL_DEPTH_CLAMP);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        glDisable(GL_FRAMEBUFFER_SRGB);
        glDepthRange(0.0, 1.0);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glFrontFace(GL_CCW);
        glDisablei(GL_BLEND, 0);
        glDisablei(GL_BLEND, 1);
        glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glColorMaski(1, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        const std::size_t center = (32u * 64u + 32u) * 3u;
        const std::size_t corner = 0;
        check("lit geometry is non-background and finite",
              pixels[center] + pixels[center + 1] + pixels[center + 2] > 20u);
        check("procedural environment fills background",
              pixels[corner] + pixels[corner + 1] + pixels[corner + 2] > 20u);

        UHardwareRasterizer forwardRasterizer;
        UGPUMeshCache forwardCache(adapter);
        auto renderFrame = [&](FRenderScene& frameScene,
                               const FRenderQuality& frameQuality)
        {
            std::vector<unsigned char> result(64u * 64u * 3u);
            const bool environmentOK = lighting.PrepareEnvironment(
                frameScene, ContextGeneration(), &diagnostic);
            bool lightingOK = false;
            if (frameScene.shadingModel == ERenderShadingModel::Phong) {
                cache.BeginFrame();
                const bool geometryOK = environmentOK && rasterizer.RenderGeometry(
                    frameScene, frameQuality, cache, gbuffer, ContextGeneration(), &diagnostic);
                cache.ReleaseUnused();
                lightingOK = geometryOK && renderLighting(frameScene, frameQuality);
            } else {
                auto commands = lightingDevice.CreateCommandList();
                auto& hdr = *presentation.HDRResource();
                auto& depth = *gbuffer.DepthResource();
                auto* sky = lighting.EnvironmentResource();
                forwardCache.BeginFrame();
                lightingOK = environmentOK && commands &&
                    forwardRasterizer.RenderDepthPrePass(frameScene, forwardCache, depth,
                        ContextGeneration(), lightingDevice, *commands, true, &diagnostic) &&
                    forwardRasterizer.RenderForwardBackground(frameScene, frameQuality, hdr, depth,
                        sky, false, lightingDevice, *commands, &diagnostic) &&
                    forwardRasterizer.RenderForwardBasePass(frameScene, frameQuality, forwardCache,
                        hdr, depth, sky, ContextGeneration(), lightingDevice, *commands, &diagnostic);
                forwardCache.ReleaseUnused();
            }
            const bool bound = target.Begin();
            const bool presentOK = bound && lightingOK &&
                presentation.Present(*presentation.HDRResource(), target, frameQuality, 64, 64, &diagnostic);
            if (presentOK)
                glReadPixels(0, 0, 64, 64, GL_RGB, GL_UNSIGNED_BYTE, result.data());
            if (bound) target.End();
            if (!presentOK && !diagnostic.empty())
                std::fprintf(stderr, "%s\n", diagnostic.c_str());
            return std::make_pair(presentOK, result);
        };

        auto imageDifference = [](const std::vector<unsigned char>& a,
                                  const std::vector<unsigned char>& b)
        {
            std::uint64_t difference = 0;
            for (std::size_t i = 0; i < a.size(); ++i)
                difference += static_cast<std::uint64_t>(std::abs(
                    static_cast<int>(a[i]) - static_cast<int>(b[i])));
            return difference;
        };
        auto imageEnergy = [](const std::vector<unsigned char>& image)
        {
            std::uint64_t energy = 0;
            for (unsigned char value : image) energy += value;
            return energy;
        };

        struct FSplitLightingProbe
        {
            bool valid = false;
            glm::vec3 environmentAmbient = glm::vec3(0.0f);
            glm::vec3 unshadowedDirect = glm::vec3(0.0f);
            glm::vec3 emissive = glm::vec3(0.0f);
            glm::vec4 cornerEnvironmentAmbient = glm::vec4(0.0f);
            glm::vec4 cornerUnshadowedDirect = glm::vec4(0.0f);
        };
        auto renderSplitProbe = [&](FRenderScene& probeScene,
                                    const FRenderQuality& probeQuality)
        {
            FSplitLightingProbe probe;
            cache.BeginFrame();
            const bool environmentOK = lighting.PrepareEnvironment(
                probeScene, ContextGeneration(), &diagnostic);
            const bool geometryOK = environmentOK && rasterizer.RenderGeometry(
                probeScene, probeQuality, cache, gbuffer,
                ContextGeneration(), &diagnostic);
            cache.ReleaseUnused();
            auto commands = lightingDevice.CreateCommandList();
            auto& hdr = *presentation.HDRResource();
            probe.valid = geometryOK && commands &&
                lighting.Render(probeScene, probeQuality, gbuffer, hdr, lightingDevice, *commands,
                                ERasterLightingStage::Indirect, &diagnostic);
            if (probe.valid)
            {
                const auto indirectCenter = TestReadHDRPixel(hdr, 32, 32);
                probe.cornerEnvironmentAmbient = TestReadHDRPixel(hdr, 0, 0);
                const auto emissive = TestReadHDRPixel(
                    *gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive), 32, 32);
                probe.emissive = glm::vec3(emissive);
                probe.environmentAmbient = glm::vec3(indirectCenter) - probe.emissive;
                probe.valid = lighting.Render(probeScene, probeQuality, gbuffer, hdr,
                    lightingDevice, *commands, ERasterLightingStage::Direct, &diagnostic);
                probe.unshadowedDirect = glm::vec3(TestReadHDRPixel(hdr, 32, 32) - indirectCenter);
                probe.cornerUnshadowedDirect = TestReadHDRPixel(hdr, 0, 0) - probe.cornerEnvironmentAmbient;
            }
            return probe;
        };

        float centerPositionData[4] = {};
        float centerNormalData[4] = {};
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::PositionCoverage)));
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_FLOAT, centerPositionData);
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::ShadingNormal)));
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_FLOAT, centerNormalData);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        const glm::vec3 centerPosition(centerPositionData[0], centerPositionData[1],
                                       centerPositionData[2]);
        const glm::vec3 centerNormal = glm::normalize(glm::vec3(
            centerNormalData[0], centerNormalData[1], centerNormalData[2]));

        FRenderScene distanceScene = scene;
        distanceScene.meshes.front().shadingModel = ERenderShadingModel::Phong;
        distanceScene.meshes.front().materialOverride->ao = 0.0f;
        distanceScene.meshes.front().materialOverride->baseColor = glm::vec3(1.0f);
        distanceScene.meshes.front().materialOverride->microOcclusion = 0.0f;
        distanceScene.meshes.front().materialOverride->emissive = glm::vec3(0.0f);
        FRenderQuality directOnlyQuality = quality;
        directOnlyQuality.ambientStrength = 0.0f;
        auto distanceProbe = [&](float distance)
        {
            distanceScene.pointLights = {{centerPosition + centerNormal * distance,
                                          glm::vec3(0.25f)}};
            return renderSplitProbe(distanceScene, directOnlyQuality);
        };
        const FSplitLightingProbe atDistanceOne = distanceProbe(1.0f);
        const FSplitLightingProbe atDistanceTwo = distanceProbe(2.0f);
        const FSplitLightingProbe atDistanceFour = distanceProbe(4.0f);
        const float energyOne = atDistanceOne.unshadowedDirect.r;
        const float energyTwo = atDistanceTwo.unshadowedDirect.r;
        const float energyFour = atDistanceFour.unshadowedDirect.r;
        check("point light direct target follows inverse-square distance",
              atDistanceOne.valid && atDistanceTwo.valid && atDistanceFour.valid &&
              energyTwo > 0.0f && energyFour > 0.0f &&
              std::fabs(energyOne / energyTwo - 4.0f) < 0.08f &&
              std::fabs(energyOne / energyFour - 16.0f) < 0.32f);
        std::printf("visual-probe distance-light E1=%.6f E2=%.6f E4=%.6f ratios=(%.6f,%.6f)\n",
            energyOne, energyTwo, energyFour, energyOne / energyTwo,
            energyOne / energyFour);

        FRenderScene ambientEmissiveScene = distanceScene;
        ambientEmissiveScene.pointLights.clear();
        ambientEmissiveScene.meshes.front().materialOverride->ao = 0.4f;
        ambientEmissiveScene.meshes.front().materialOverride->emissive = glm::vec3(0.2f);
        FSplitLightingProbe ambientEmissive = renderSplitProbe(
            ambientEmissiveScene, quality);
        check("ambient and emissive stay separate from zero direct light",
              ambientEmissive.valid &&
              ambientEmissive.environmentAmbient.r > 0.0f &&
              ambientEmissive.environmentAmbient.r < 0.2f &&
              ambientEmissive.emissive.r > 0.19f &&
              glm::length(ambientEmissive.unshadowedDirect) < 0.001f);
        check("light pass preserves background sky RGB and alpha",
              ambientEmissive.cornerEnvironmentAmbient.r > 0.0f &&
              std::fabs(ambientEmissive.cornerEnvironmentAmbient.a - 1.0f) < 0.001f &&
              glm::length(ambientEmissive.cornerUnshadowedDirect) < 0.001f);

        FRenderScene hdrScene = distanceScene;
        hdrScene.meshes.front().materialOverride->emissive = glm::vec3(2.0f);
        hdrScene.pointLights = {{glm::vec3(0.0f, 0.0f, -3.0f), glm::vec3(2.0f)}};
        const auto hdrFrame = renderFrame(hdrScene, quality);
        std::vector<float> hdrPixels(64u * 64u * 4u);
        glBindTexture(GL_TEXTURE_2D, presentation.HDRTexture());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hdrPixels.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        const std::size_t hdrCenter = (32u * 64u + 32u) * 4u;
        check("linear HDR remains above one until ACES presentation",
              hdrFrame.first && hdrPixels[hdrCenter] > 1.0f &&
              hdrFrame.second[center] > 0u && hdrFrame.second[center] < 255u &&
              hdrFrame.second[center + 1] < 255u &&
              hdrFrame.second[center + 2] < 255u);

        FRenderScene signedHDRScene = distanceScene;
        signedHDRScene.pointLights.clear();
        signedHDRScene.meshes.front().materialOverride->ao = 0.0f;
        signedHDRScene.meshes.front().materialOverride->baseColor = glm::vec3(0.0f);
        signedHDRScene.meshes.front().materialOverride->microOcclusion = 0.0f;
        signedHDRScene.meshes.front().materialOverride->emissive =
            glm::vec3(-0.25f, 0.5f, 0.25f);
        FRenderQuality signedHDRQuality = quality;
        signedHDRQuality.ambientStrength = 0.0f;
        const auto signedHDRFrame = renderFrame(signedHDRScene, signedHDRQuality);
        glBindTexture(GL_TEXTURE_2D, presentation.HDRTexture());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, hdrPixels.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        check("linear HDR composition preserves signed components",
              signedHDRFrame.first && hdrPixels[hdrCenter] < -0.2f &&
              hdrPixels[hdrCenter + 1] > 0.45f &&
              hdrPixels[hdrCenter + 2] > 0.2f);

        scene.shadingModel = scene.meshes.front().shadingModel = ERenderShadingModel::Flat;
        const auto flat = renderFrame(scene, quality);
        scene.shadingModel = scene.meshes.front().shadingModel = ERenderShadingModel::Gouraud;
        const auto gouraud = renderFrame(scene, quality);
        scene.shadingModel = scene.meshes.front().shadingModel = ERenderShadingModel::Phong;
        const auto phong = renderFrame(scene, quality);
        check("Flat/Gouraud/Phong frames all render",
              flat.first && gouraud.first && phong.first);
        check("Flat is a distinct face-constant lighting result",
              imageDifference(flat.second, phong.second) > 500u);
        check("Gouraud vertex lighting differs from per-pixel Phong",
              imageDifference(gouraud.second, phong.second) > 100u);

        FRenderScene oneLightScene = scene;
        oneLightScene.pointLights.resize(1);
        const auto oneLight = renderFrame(oneLightScene, quality);
        const auto twoLights = renderFrame(scene, quality);
        check("second point light contributes additively",
              oneLight.first && twoLights.first &&
              imageEnergy(twoLights.second) > imageEnergy(oneLight.second) + 100u);

        FRenderQuality noAmbient = quality;
        noAmbient.ambientStrength = 0.0f;
        const auto ambientOff = renderFrame(scene, noAmbient);
        const auto ambientOn = renderFrame(scene, quality);
        check("ambient strength changes visible geometry",
              ambientOff.first && ambientOn.first &&
              imageEnergy(ambientOn.second) > imageEnergy(ambientOff.second) + 100u);

        FRenderScene lowMaterialAmbientScene = scene;
        lowMaterialAmbientScene.pointLights.clear();
        lowMaterialAmbientScene.meshes.front().materialOverride->ao = 0.01f;
        lowMaterialAmbientScene.meshes.front().materialOverride->emissive = glm::vec3(0.0f);
        const auto lowMaterialAmbient = renderFrame(lowMaterialAmbientScene, quality);
        FRenderScene highMaterialAmbientScene = lowMaterialAmbientScene;
        highMaterialAmbientScene.meshes.front().materialOverride->ao = 0.8f;
        const auto highMaterialAmbient = renderFrame(highMaterialAmbientScene, quality);
        const int lowAmbientCenter =
            lowMaterialAmbient.second[center] +
            lowMaterialAmbient.second[center + 1] +
            lowMaterialAmbient.second[center + 2];
        const int highAmbientCenter =
            highMaterialAmbient.second[center] +
            highMaterialAmbient.second[center + 1] +
            highMaterialAmbient.second[center + 2];
        check("material ambient coefficient controls environment fill",
              lowMaterialAmbient.first && highMaterialAmbient.first &&
              highAmbientCenter > lowAmbientCenter + 20);

        FRenderQuality depthQuality = quality;
        depthQuality.depthView = true;
        const auto depthFrame = renderFrame(scene, depthQuality);
        const std::size_t depthCenter = (32u * 64u + 32u) * 3u;
        check("depth visualization separates geometry from background",
              depthFrame.first && depthFrame.second[depthCenter] > 0u &&
              depthFrame.second[0] == 0u &&
              depthFrame.second[depthCenter] == depthFrame.second[depthCenter + 1] &&
              depthFrame.second[depthCenter] == depthFrame.second[depthCenter + 2]);

        material.baseColor = glm::vec3(1.0f);
        material.texWidth = 2;
        material.texHeight = 2;
        material.texChannels = 3;
        material.diffuseTexPath = "Test/Fixtures/Checker2x2.ppm";
        material.wrapMode = EWrapMode::Repeat;
        material.uvTiling = glm::vec2(2.0f);
        material.texData = {
            255, 255, 255, 20, 20, 20,
            20, 20, 20, 255, 255, 255,
        };
        scene.meshes.front().uvTiling = glm::vec2(2.0f);
        GLuint hostileGeometrySamplers[2] = {};
        GLuint hostileEnvironmentBinding = 0;
        glGenSamplers(2, hostileGeometrySamplers);
        glSamplerParameteri(hostileGeometrySamplers[0], GL_TEXTURE_MIN_FILTER,
                            GL_NEAREST_MIPMAP_NEAREST);
        glSamplerParameteri(hostileGeometrySamplers[1], GL_TEXTURE_MIN_FILTER,
                            GL_NEAREST_MIPMAP_NEAREST);
        glGenTextures(1, &hostileEnvironmentBinding);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, hostileGeometrySamplers[0]);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, hostileEnvironmentBinding);
        glBindSampler(1, hostileGeometrySamplers[1]);
        glActiveTexture(GL_TEXTURE5);
        const std::uint64_t textureUploadsBefore = rasterizer.MaterialTextureUploads();
        const std::uint64_t textureFailuresBefore =
            rasterizer.MaterialTextureUploadFailures();
        cache.BeginFrame();
        glActiveTexture(GL_TEXTURE0 - 1);
        const bool hostilePreexistingErrorDrained = rasterizer.RenderGeometry(
            scene, quality, cache, gbuffer, ContextGeneration(), &diagnostic);
        cache.ReleaseUnused();
        GLint activeAfterHostileError = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeAfterHostileError);
        const GLuint hostileFirstTexture = static_cast<GLuint>(
            TestMaterialTexture(rasterizer, &material));
        GLfloat hostileFirstAnisotropy = 1.0f;
        GLfloat hostileFirstMaximum = 1.0f;
        if (GLEW_EXT_texture_filter_anisotropic)
        {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, hostileFirstTexture);
            glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                &hostileFirstAnisotropy);
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT,
                &hostileFirstMaximum);
            glBindTexture(GL_TEXTURE_2D, 0);
            glActiveTexture(GL_TEXTURE5);
        }
        check("first material upload drains hostile GL error before capability probe",
              hostilePreexistingErrorDrained &&
              rasterizer.MaterialTextureUploads() == textureUploadsBefore + 1u &&
              rasterizer.MaterialTextureUploadFailures() == textureFailuresBefore &&
              hostileFirstTexture != 0u &&
              std::fabs(hostileFirstAnisotropy -
                  (GLEW_EXT_texture_filter_anisotropic
                      ? std::min(quality.anisotropy, hostileFirstMaximum)
                      : 1.0f)) < 0.001f &&
              activeAfterHostileError == GL_TEXTURE5);
        rasterizer.InjectNextMaterialTextureUploadFailureForTesting();
        material.texData[0] = 254;
        material.MarkRuntimeDirty();
        const auto checkerFailedUpload = renderFrame(scene, quality);
        check("failed material texture upload is transactional",
              !checkerFailedUpload.first &&
              rasterizer.MaterialTextureUploads() == textureUploadsBefore + 1u &&
              rasterizer.MaterialTextureUploadFailures() == textureFailuresBefore + 1u);
        const auto checkerFirst = renderFrame(scene, quality);
        const std::uint64_t textureUploadsAfterFirst = rasterizer.MaterialTextureUploads();
        const auto checkerSecond = renderFrame(scene, quality);
        const ERenderShadingModel savedTexturedModel = scene.shadingModel;
        std::array<std::pair<bool, std::vector<unsigned char>>, 3>
            distantTexturedFrames;
        for (int model = 0; model < 3; ++model)
        {
            scene.shadingModel = scene.meshes.front().shadingModel = static_cast<ERenderShadingModel>(model);
            distantTexturedFrames[static_cast<std::size_t>(model)] =
                renderFrame(scene, quality);
        }
        scene.shadingModel = scene.meshes.front().shadingModel = savedTexturedModel;
        check("distant high-frequency texture renders through mip-filtered Flat Gouraud and Phong paths",
              distantTexturedFrames[0].first && distantTexturedFrames[1].first &&
              distantTexturedFrames[2].first &&
              imageDifference(distantTexturedFrames[0].second,
                              distantTexturedFrames[1].second) > 0u &&
              imageDifference(distantTexturedFrames[1].second,
                              distantTexturedFrames[2].second) > 0u);
        GLint restoredGeometryActiveTexture = 0;
        GLint restoredGeometryEnvironment = 0;
        GLint restoredGeometrySamplers[2] = {};
        glGetIntegerv(GL_ACTIVE_TEXTURE, &restoredGeometryActiveTexture);
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &restoredGeometryEnvironment);
        glGetIntegeri_v(GL_SAMPLER_BINDING, 0, &restoredGeometrySamplers[0]);
        glGetIntegeri_v(GL_SAMPLER_BINDING, 1, &restoredGeometrySamplers[1]);
        glActiveTexture(GL_TEXTURE5);
        check("checker texture uploads once and remains cached",
              checkerFirst.first && checkerSecond.first &&
              textureUploadsAfterFirst == textureUploadsBefore + 2u &&
              rasterizer.MaterialTextureUploads() == textureUploadsAfterFirst);
        const GLuint rasterMaterialTexture = static_cast<GLuint>(
            TestMaterialTexture(rasterizer, &material));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, rasterMaterialTexture);
        GLint rasterInternal = 0, rasterMinFilter = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0,
            GL_TEXTURE_INTERNAL_FORMAT, &rasterInternal);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
            &rasterMinFilter);
        GLint rasterMipWidth = 0, rasterMipHeight = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 1, GL_TEXTURE_WIDTH,
            &rasterMipWidth);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 1, GL_TEXTURE_HEIGHT,
            &rasterMipHeight);
        GLfloat rasterAnisotropy = 1.0f, implementationAnisotropy = 1.0f;
        if (GLEW_EXT_texture_filter_anisotropic)
        {
            glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                &rasterAnisotropy);
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT,
                &implementationAnisotropy);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE5);
        check("raster material texture is sRGB with a complete trilinear mip chain",
              rasterMaterialTexture != 0 && rasterInternal == GL_SRGB8_ALPHA8 &&
              rasterMinFilter == GL_LINEAR_MIPMAP_LINEAR &&
              rasterMipWidth == 1 && rasterMipHeight == 1);
        check("raster anisotropy is capability bounded",
              std::fabs(rasterAnisotropy -
                  (GLEW_EXT_texture_filter_anisotropic
                      ? std::min(quality.anisotropy, implementationAnisotropy)
                      : 1.0f)) < 0.001f);
        FRenderQuality oneXAnisotropy = quality;
        oneXAnisotropy.anisotropy = 1.0f;
        const auto checkerOneX = renderFrame(scene, oneXAnisotropy);
        const GLuint rasterMaterialTextureAfterQualityChange =
            static_cast<GLuint>(TestMaterialTexture(rasterizer, &material));
        GLfloat rasterUpdatedAnisotropy = 1.0f;
        if (GLEW_EXT_texture_filter_anisotropic)
        {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, rasterMaterialTextureAfterQualityChange);
            glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                &rasterUpdatedAnisotropy);
            glBindTexture(GL_TEXTURE_2D, 0);
            glActiveTexture(GL_TEXTURE5);
        }
        check("raster quality-only anisotropy changes update the resident texture",
              checkerOneX.first &&
              rasterMaterialTextureAfterQualityChange == rasterMaterialTexture &&
              std::fabs(rasterUpdatedAnisotropy - 1.0f) < 0.001f &&
              rasterizer.MaterialTextureUploads() == textureUploadsAfterFirst);
        check("geometry ignores hostile samplers and restores units zero/one",
              restoredGeometryActiveTexture == GL_TEXTURE5 &&
              restoredGeometryEnvironment ==
                  static_cast<GLint>(hostileEnvironmentBinding) &&
              restoredGeometrySamplers[0] ==
                  static_cast<GLint>(hostileGeometrySamplers[0]) &&
              restoredGeometrySamplers[1] ==
                  static_cast<GLint>(hostileGeometrySamplers[1]));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer(GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::BaseColorRoughness));
        std::vector<float> checkerColors(64u * 64u * 4u);
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, checkerColors.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        const float untexturedRed = scene.meshes.front().materialOverride->Phong().kd.r;
        float darkestRed = untexturedRed, brightestRed = 0.0f;
        for (std::size_t i = 0; i < checkerColors.size(); i += 4) {
            const float red = checkerColors[i];
            if (red > 0.0f && red <= untexturedRed + 0.001f) {
                darkestRed = std::min(darkestRed, red);
                brightestRed = std::max(brightestRed, red);
            }
        }
        std::printf("visual-probe checker diffuse red range [%.6f, %.6f], untextured %.6f\n",
            darkestRed, brightestRed, untexturedRed);
        check("checker texture modulates the deferred diffuse color",
              checkerFirst.first && darkestRed < 0.8f * untexturedRed &&
              brightestRed - darkestRed > 0.05f * untexturedRed);
        material.texData[0] = 64;
        material.MarkRuntimeDirty();
        rasterizer.InjectNextMaterialTextureUploadFailureForTesting();
        const auto checkerFailedEdit = renderFrame(scene, quality);
        check("failed live texture refresh retains the committed cache",
              !checkerFailedEdit.first &&
              rasterizer.MaterialTextureUploads() == textureUploadsAfterFirst &&
              rasterizer.MaterialTextureUploadFailures() == textureFailuresBefore + 2u);
        const auto checkerEdited = renderFrame(scene, quality);
        check("live texture byte edits refresh the cached texture",
              checkerEdited.first &&
              rasterizer.MaterialTextureUploads() == textureUploadsAfterFirst + 1u);
        const std::uint64_t uploadsBeforeRuntimeRevision =
            rasterizer.MaterialTextureUploads();
        material.MarkRuntimeDirty();
        const auto checkerRevisionOnly = renderFrame(scene, quality);
        check("runtime-only material revisions refresh raster texture storage",
              checkerRevisionOnly.first && rasterizer.MaterialTextureUploads() ==
                  uploadsBeforeRuntimeRevision + 1u);
        material.texWidth = material.texHeight = 1;
        material.texChannels = 1;
        material.texData = {37u};
        material.MarkRuntimeDirty();
        const auto grayRasterFrame = renderFrame(scene, quality);
        unsigned char grayRasterTexel[4] = {};
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
            TestMaterialTexture(rasterizer, &material)));
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                      grayRasterTexel);
        material.texChannels = 2;
        material.texData = {61u, 173u};
        material.MarkRuntimeDirty();
        const auto grayAlphaRasterFrame = renderFrame(scene, quality);
        unsigned char grayAlphaRasterTexel[4] = {};
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
            TestMaterialTexture(rasterizer, &material)));
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                      grayAlphaRasterTexel);
        glBindTexture(GL_TEXTURE_2D, 0);
        check("one-channel raster base color expands gray with opaque alpha",
              grayRasterFrame.first && grayRasterTexel[0] == 37u &&
              grayRasterTexel[1] == 37u && grayRasterTexel[2] == 37u &&
              grayRasterTexel[3] == 255u);
        check("two-channel raster base color expands gray and preserves alpha",
              grayAlphaRasterFrame.first && grayAlphaRasterTexel[0] == 61u &&
              grayAlphaRasterTexel[1] == 61u && grayAlphaRasterTexel[2] == 61u &&
              grayAlphaRasterTexel[3] == 173u);
        material.texData.clear();
        material.texWidth = material.texHeight = material.texChannels = 0;
        material.diffuseTexPath.clear();
        material.uvTiling = glm::vec2(1.0f);
        scene.meshes.front().uvTiling = glm::vec2(1.0f);
        material.baseColor = glm::vec3(0.25f, 0.4f, 0.85f);
        material.texture = 0;
        material.MarkRuntimeDirty();
        const auto externalFallbackReference = renderFrame(scene, quality);
        GLuint hostileLegacyTexture = 0;
        const unsigned char hostileLegacyPixels[16] = {
            255, 0, 0, 255, 255, 0, 0, 255,
            255, 0, 0, 255, 255, 0, 0, 255,
        };
        glGenTextures(1, &hostileLegacyTexture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, hostileLegacyTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA,
            GL_UNSIGNED_BYTE, hostileLegacyPixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
        material.texture = hostileLegacyTexture;
        const auto hostileExternalFrame = renderFrame(scene, quality);
        GLint hostileExternalMinFilter = 0;
        glBindTexture(GL_TEXTURE_2D, hostileLegacyTexture);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
            &hostileExternalMinFilter);
        glBindTexture(GL_TEXTURE_2D, 0);
        check("legacy external linear material textures use the scalar fallback",
              externalFallbackReference.first && hostileExternalFrame.first &&
              imageDifference(externalFallbackReference.second,
                              hostileExternalFrame.second) == 0u &&
              TestMaterialTexture(rasterizer, &material) == 0u &&
              hostileExternalMinFilter == GL_NEAREST);
        material.texture = 0;
        glDeleteTextures(1, &hostileLegacyTexture);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindSampler(1, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glDeleteSamplers(2, hostileGeometrySamplers);
        glDeleteTextures(1, &hostileEnvironmentBinding);
        glActiveTexture(GL_TEXTURE0);

        const char* temporaryHDR = "task8_environment.tmp.hdr";
        {
            std::ofstream hdr(temporaryHDR, std::ios::binary);
            hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
            const unsigned char rgbe[16] = {
                240, 20, 10, 129, 10, 220, 30, 129,
                15, 30, 240, 129, 210, 180, 20, 129,
            };
            hdr.write(reinterpret_cast<const char*>(rgbe), sizeof(rgbe));
        }
        FRenderScene ambientOnlyScene = scene;
        ambientOnlyScene.pointLights.clear();
        const auto gradientAmbientFrame = renderFrame(ambientOnlyScene, quality);
        const auto gradientFrame = renderFrame(scene, quality);
        scene.environment.skyPath = temporaryHDR;
        ambientOnlyScene.environment.skyPath = temporaryHDR;
        const std::uint64_t environmentFailuresBefore =
            lighting.Stats().environmentTextureUploadFailures;
        lighting.InjectNextEnvironmentTextureUploadFailureForTesting();
        const auto failedHDRIFrame = renderFrame(scene, quality);
        check("failed HDRI upload is transactional and retryable",
              !failedHDRIFrame.first &&
              lighting.Stats().environmentTextureUploads == 0u &&
              lighting.Stats().environmentTextureUploadFailures ==
                  environmentFailuresBefore + 1u);
        glActiveTexture(GL_TEXTURE0 - 1);
        const auto hdriFrame = renderFrame(scene, quality);
        const auto hdriAmbientFrame = renderFrame(ambientOnlyScene, quality);
        check("HDRI changes sky/background and uploads once",
              gradientFrame.first && hdriFrame.first &&
              imageDifference(gradientFrame.second, hdriFrame.second) > 500u &&
              lighting.Stats().environmentTextureUploads == 1u);
        const int ambientGeometryDelta =
            std::abs(static_cast<int>(gradientAmbientFrame.second[center]) -
                     static_cast<int>(hdriAmbientFrame.second[center])) +
            std::abs(static_cast<int>(gradientAmbientFrame.second[center + 1]) -
                     static_cast<int>(hdriAmbientFrame.second[center + 1])) +
            std::abs(static_cast<int>(gradientAmbientFrame.second[center + 2]) -
                     static_cast<int>(hdriAmbientFrame.second[center + 2]));
        check("HDRI changes geometry ambient contribution",
              gradientAmbientFrame.first && hdriAmbientFrame.first &&
              ambientGeometryDelta > 3);
        FRenderScene gouraudHDRIScene = ambientOnlyScene;
        gouraudHDRIScene.shadingModel = gouraudHDRIScene.meshes.front().shadingModel = ERenderShadingModel::Gouraud;
        const auto gouraudHDRIFrame = renderFrame(gouraudHDRIScene, quality);
        const auto gouraudLit = TestReadHDRPixel(*presentation.HDRResource(), 32, 32);
        FRenderScene phongHDRIScene = ambientOnlyScene;
        phongHDRIScene.meshes.front().shadingModel = ERenderShadingModel::Phong;
        const auto phongHDRIFrame = renderFrame(phongHDRIScene, quality);
        check("Gouraud forward pass supplies environment ambient with zero direct lights",
              gouraudHDRIFrame.first &&
              gouraudLit[0] + gouraudLit[1] + gouraudLit[2] > 0.01f);
        check("ambient-only Gouraud and Phong use the same interpolated shading normal",
              phongHDRIFrame.first &&
              imageDifference(gouraudHDRIFrame.second, phongHDRIFrame.second) < 10u);

        const char* replacementHDR = "task8_environment_replacement.tmp.hdr";
        {
            std::ofstream hdr(replacementHDR, std::ios::binary);
            hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
            const unsigned char rgbe[16] = {
                20, 210, 240, 129, 230, 25, 180, 129,
                210, 210, 20, 129, 30, 35, 220, 129,
            };
            hdr.write(reinterpret_cast<const char*>(rgbe), sizeof(rgbe));
        }
        const GLuint committedEnvironment = lighting.EnvironmentTexture();
        scene.environment.skyPath = replacementHDR;
        lighting.InjectNextEnvironmentTextureUploadFailureForTesting();
        const auto failedHDRIReplacement = renderFrame(scene, quality);
        check("failed HDRI refresh retains the committed cache",
              !failedHDRIReplacement.first &&
              lighting.EnvironmentTexture() == committedEnvironment &&
              lighting.Stats().environmentTextureUploads == 1u &&
              lighting.Stats().environmentTextureUploadFailures ==
                  environmentFailuresBefore + 2u);
        glActiveTexture(GL_TEXTURE0 - 1);
        const auto replacedHDRI = renderFrame(scene, quality);
        check("failed HDRI refresh retries the same source next frame",
              replacedHDRI.first &&
              lighting.EnvironmentTexture() != committedEnvironment &&
              lighting.Stats().environmentTextureUploads == 2u);
        const auto hdriCached = renderFrame(scene, quality);
        check("unchanged HDRI remains cached",
              hdriCached.first && lighting.Stats().environmentTextureUploads == 2u);
        std::remove(temporaryHDR);
        std::remove(replacementHDR);
        scene.environment.skyPath.clear();

        GLint maximumTextureSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximumTextureSize);
        {
            FOpenGLDevice device(ContextGeneration());
            FRHITextureDesc oversized; oversized.width = maximumTextureSize + 1; oversized.height = 1;
            GLint priorTexture = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &priorTexture);
            const auto failedTexture = device.CreateTexture(oversized);
            GLint restoredTexture = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &restoredTexture);
            check("RHI oversized texture returns no wrapper and restores binding",
                  !failedTexture && restoredTexture == priorTexture && glGetError() == GL_NO_ERROR);
        }
        {
            UWorld oversizedWorld;
            FSceneRenderer oversizedRenderer; oversizedRenderer.Init();
            const auto allocationsBefore = oversizedRenderer.Stats().primaryResourceAllocations;
            FRenderTarget oversizedTarget = FRenderTarget::DefaultFramebuffer(maximumTextureSize / 2 + 1, 450, ContextGeneration());
            FRenderQuality oversizedQuality; oversizedQuality.ssaa = 2;
            FRenderFeatures oversizedFeatures;
            FBackendSelection oversizedSelection;
            const bool rejected = !oversizedRenderer.Render(oversizedWorld, oversizedWorld.GetCamera(), oversizedTarget,
                oversizedFeatures, oversizedQuality, oversizedSelection, ContextGeneration(), nullptr, 0);
            check("forward SSAA2 over-limit size is rejected before graph allocation",
                  rejected && oversizedRenderer.Stats().primaryResourceAllocations == allocationsBefore);
            oversizedRenderer.Shutdown();
        }
        const std::uint64_t presentationRevision = presentation.ResourceRevision();
        const unsigned committedHDR = presentation.HDRTexture();
        check("failed HDR resize preserves the committed target",
              !presentation.Resize(maximumTextureSize + 1, 48,
                                   ContextGeneration(), &diagnostic) &&
              presentation.HDRTexture() == committedHDR &&
              presentation.Width() == 64 && presentation.Height() == 64 &&
              presentation.ResourceRevision() == presentationRevision);
        check("HDR output resize recreates once and then reuses",
              presentation.Resize(80, 48, ContextGeneration(), &diagnostic) &&
              presentation.Resize(64, 64, ContextGeneration(), &diagnostic) &&
              presentation.ResourceRevision() == presentationRevision + 2u &&
              presentation.Resize(64, 64, ContextGeneration(), &diagnostic) &&
              presentation.ResourceRevision() == presentationRevision + 2u);

        std::unique_ptr<UMesh> slottedCube(UMesh::GenerateCube(glm::vec3(0.8f)));
        Material redSlot;
        redSlot.baseColor = glm::vec3(0.9f, 0.05f, 0.05f);
        Material greenSlot;
        greenSlot.baseColor = glm::vec3(0.05f, 0.9f, 0.05f);
        slottedCube->materials = {redSlot, greenSlot};
        slottedCube->triMaterial.resize(12);
        for (std::size_t triangle = 0; triangle < slottedCube->triMaterial.size(); ++triangle)
            slottedCube->triMaterial[triangle] = triangle == 9 ? 1u : 0u;
        slottedCube->FinalizeGeometry();
        FRenderScene slottedScene = scene;
        slottedScene.meshes.clear();
        FRenderMeshInstance slotted;
        slotted.mesh = slottedCube.get();
        slotted.modelTransform = glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -6));
        slotted.modelTransform = slotted.modelTransform *
            glm::rotate(glm::mat4(1.0f), 24.0f, glm::vec3(0, 1, 0));
        slotted.normalTransform = glm::transpose(glm::inverse(glm::mat3(slotted.modelTransform)));
        for (std::size_t slot = 0; slot < slottedCube->materials.size(); ++slot)
        {
            FResolvedRenderMaterial slotMaterial;
            slotMaterial.source = &slottedCube->materials[slot];
            slotMaterial.baseColor = slottedCube->materials[slot].baseColor;
            slotted.materialSlots.push_back(slotMaterial);
            slotted.materialSlotIdentities.push_back(static_cast<std::uint32_t>(201 + slot));
        }
        slotted.triangleMaterialSlots = &slottedCube->triMaterial;
        slotted.triangleMaterialSlotCount = slottedCube->triMaterial.size();
        slotted.objectIdentity = 77;
        slottedScene.meshes.push_back(slotted);
        const auto slottedDrawsBefore = rasterizer.IndexedDrawCalls();
        const auto slottedFrame = renderFrame(slottedScene, quality);
        check("multi-material cube BasePass draws once per section",
              slottedFrame.first && slottedCube->Sections().size() == 2 &&
              rasterizer.IndexedDrawCalls() - slottedDrawsBefore == slottedCube->Sections().size());
        std::vector<float> slotAlbedo(64u * 64u * 4u);
        std::vector<std::uint32_t> slotIdentity(64u * 64u * 2u);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::BaseColorRoughness)));
        glReadPixels(0, 0, 64, 64, GL_RGBA, GL_FLOAT, slotAlbedo.data());
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::Identity)));
        glReadPixels(0, 0, 64, 64, GL_RG_INTEGER, GL_UNSIGNED_INT, slotIdentity.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        bool foundRedSlot = false, foundGreenSlot = false;
        for (std::size_t pixel = 0; pixel < 64u * 64u; ++pixel)
        {
            foundRedSlot = foundRedSlot || slotIdentity[pixel * 2 + 1] == 201u;
            foundGreenSlot = foundGreenSlot || slotIdentity[pixel * 2 + 1] == 202u;
        }
        check("two mesh material slots preserve distinct identities/colors",
              slottedFrame.first && foundRedSlot && foundGreenSlot);
        FResolvedRenderMaterial blueOverride;
        Material blueMaterial;
        blueMaterial.baseColor = glm::vec3(0.05f, 0.1f, 0.9f);
        blueOverride.source = &blueMaterial;
        blueOverride.baseColor = blueMaterial.baseColor;
        slottedScene.meshes.front().materialOverride = blueOverride;
        slottedScene.meshes.front().materialOverrideIdentity = 303;
        const auto overrideFrame = renderFrame(slottedScene, quality);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(gbuffer));
        glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::Identity)));
        glReadPixels(0, 0, 64, 64, GL_RG_INTEGER, GL_UNSIGNED_INT, slotIdentity.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        bool foundOverride = false, foundSlotUnderOverride = false;
        for (std::size_t pixel = 0; pixel < 64u * 64u; ++pixel)
        {
            foundOverride = foundOverride || slotIdentity[pixel * 2 + 1] == 303u;
            foundSlotUnderOverride = foundSlotUnderOverride ||
                slotIdentity[pixel * 2 + 1] == 201u || slotIdentity[pixel * 2 + 1] == 202u;
        }
        check("component override wins over every triangle material slot",
              overrideFrame.first && foundOverride && !foundSlotUnderOverride);

        std::unique_ptr<UMesh> sharedCube(UMesh::GenerateCube(glm::vec3(0.2f)));
        sharedCube->material.texWidth = 2;
        sharedCube->material.texHeight = 2;
        sharedCube->material.texChannels = 3;
        sharedCube->material.diffuseTexPath = "shared://task8-checker";
        sharedCube->material.texData = {
            255, 32, 32, 32, 255, 32,
            32, 255, 32, 255, 32, 32,
        };
        FResolvedRenderMaterial cubeMaterial;
        cubeMaterial.source = &sharedCube->material;
        cubeMaterial.baseColor = glm::vec3(0.6f, 0.3f, 0.15f);
        auto sharedInstance = [&](int i)
        {
            FRenderMeshInstance shared;
            shared.mesh = sharedCube.get();
            const float x = static_cast<float>((i % 10) - 5) * 0.025f;
            const float y = static_cast<float>(((i / 10) % 10) - 5) * 0.025f;
            shared.modelTransform = glm::translate(glm::mat4(1.0f),
                glm::vec3(x, y, -6.0f - static_cast<float>(i / 100) * 0.01f));
            shared.normalTransform = glm::mat3(1.0f);
            shared.materialOverride = cubeMaterial;
            shared.materialOverrideIdentity = 101;
            shared.objectIdentity = static_cast<std::uint32_t>(i + 1);
            return shared;
        };
        const std::uint64_t uploadsBeforeShared = cache.Stats().uploads;
        const std::size_t residentsBeforeShared = cache.Stats().residentResources;
        const std::uint64_t hashesBeforeShared =
            rasterizer.MaterialTextureHashComputations();
        for (int count : {1, 100, 1000})
        {
            scene.meshes.clear();
            scene.meshes.reserve(static_cast<std::size_t>(count));
            for (int i = 0; i < count; ++i) scene.meshes.push_back(sharedInstance(i));
            const auto sharedFrame = renderFrame(scene, quality);
            check(count == 1 ? "one shared cube renders" :
                  count == 100 ? "100 shared cubes render" : "1000 shared cubes render",
                  sharedFrame.first);
        }
        check("1/100/1000 instances add one unique geometry upload",
              cache.Stats().uploads == uploadsBeforeShared + 1u &&
              cache.Stats().residentResources == residentsBeforeShared + 1u);
        check("1/100/1000 shared textured actors hash once per source per frame",
              rasterizer.MaterialTextureHashComputations() == hashesBeforeShared + 3u);
        const std::uint64_t uploadsBeforeUnchanged = cache.Stats().uploads;
        const std::uint64_t hashesBeforeUnchanged =
            rasterizer.MaterialTextureHashComputations();
        const auto unchangedSharedFrame = renderFrame(scene, quality);
        check("unchanged second frame has zero geometry uploads",
              unchangedSharedFrame.first &&
              cache.Stats().uploads == uploadsBeforeUnchanged &&
              cache.Stats().reuploads == 0u &&
              rasterizer.MaterialTextureHashComputations() ==
                  hashesBeforeUnchanged + 1u);

        FRenderScene overflowScene = scene;
        overflowScene.meshes.resize(1);
        overflowScene.pointLights.clear();
        const std::size_t lightLimit = lighting.Stats().pointLightLimit;
        for (std::size_t i = 0; i < lightLimit + 2u; ++i)
            overflowScene.pointLights.push_back({
                glm::vec3(static_cast<float>(i) * 0.1f, 3.0f, -3.0f),
                glm::vec3(0.03f),
            });
        const std::uint64_t warningsBefore = lighting.Stats().overflowWarnings;
        const auto overflowFirst = renderFrame(overflowScene, quality);
        const auto overflowSecond = renderFrame(overflowScene, quality);
        check("excess point lights truncate at queried GL3.3-safe limit",
              overflowFirst.first && overflowSecond.first &&
              lighting.Stats().uploadedPointLights == lightLimit &&
              lighting.Stats().truncatedPointLights == 2u);
        check("same overflow condition warns only once",
              lighting.Stats().overflowWarnings == warningsBefore + 1u);
        overflowScene.pointLights.back().sourceIntensity.x += 0.01f;
        overflowScene.pointLights.back().worldPosition.x += 0.02f;
        const auto animatedOverflow = renderFrame(overflowScene, quality);
        check("animated overflow scene does not warn every frame",
              animatedOverflow.first &&
              lighting.Stats().overflowWarnings == warningsBefore + 1u);
        overflowScene.pointLights.push_back({glm::vec3(9.0f), glm::vec3(0.01f)});
        const auto changedOverflowCount = renderFrame(overflowScene, quality);
        check("distinct overflow count may emit one new warning",
              changedOverflowCount.first &&
              lighting.Stats().overflowWarnings == warningsBefore + 2u);

        std::unique_ptr<UWorld> fixtureWorld = LoadRenderParityFixture();
        check("sectioned parity fixture loads", fixtureWorld != nullptr);
        if (fixtureWorld)
        {
            ACamera& fixtureCamera = fixtureWorld->GetCamera();
            fixtureCamera.SetOrientation(fixtureCamera.yaw, fixtureCamera.pitch);
            fixtureCamera.SetFOV(fixtureCamera.fov, 1.0f);
            FRenderScene parityScene = ExtractRenderScene(*fixtureWorld, fixtureCamera);
            auto byteLuminance = [](const std::vector<unsigned char>& image,
                                    int x, int y)
            {
                const std::size_t i = static_cast<std::size_t>(y * 64 + x) * 3u;
                return (image[i] * 0.2126f + image[i + 1] * 0.7152f +
                        image[i + 2] * 0.0722f) / 255.0f;
            };
            std::pair<bool, std::vector<unsigned char>> parityModes[3];
            for (int mode = 0; mode < 3; ++mode)
            {
                FRenderScene modeScene = parityScene;
                modeScene.shadingModel = static_cast<ERenderShadingModel>(mode);
                for (FRenderMeshInstance& mesh : modeScene.meshes)
                    mesh.shadingModel = modeScene.shadingModel;
                parityModes[mode] = renderFrame(modeScene, quality);
            }
            const float inverseSquareModeProbe[3][4] = {
                {0.425168f, 0.425168f, 0.416689f, 0.330339f},
                {0.429656f, 0.418158f, 0.420327f, 0.327251f},
                {0.429656f, 0.418442f, 0.417522f, 0.327534f},
            };
            const int parityProbes[4][2] = {
                {32, 32}, {22, 31}, {42, 31}, {32, 45},
            };
            bool modeProbesWithinTolerance = true;
            for (int mode = 0; mode < 3; ++mode)
                for (int probe = 0; probe < 4; ++probe)
                {
                    const float measured = byteLuminance(
                        parityModes[mode].second, parityProbes[probe][0],
                        parityProbes[probe][1]);
                    modeProbesWithinTolerance = modeProbesWithinTolerance &&
                        std::fabs(measured - inverseSquareModeProbe[mode][probe]) < 0.08f;
                }
            check("hardware Flat/Gouraud/Phong probes match PBR material baseline",
                  parityModes[0].first && parityModes[1].first &&
                  parityModes[2].first && modeProbesWithinTolerance);

            FRenderScene parityDepthScene = parityScene;
            FRenderQuality parityDepthQuality = quality;
            parityDepthQuality.depthView = true;
            const auto parityDepth = renderFrame(parityDepthScene, parityDepthQuality);
            int leftTransition = -1;
            int rightTransition = -1;
            bool priorCovered = byteLuminance(parityDepth.second, 0, 31) > 0.0f;
            for (int x = 1; x < 64; ++x)
            {
                const bool covered = byteLuminance(parityDepth.second, x, 31) > 0.0f;
                if (covered != priorCovered)
                {
                    if (leftTransition < 0) leftTransition = x;
                    else if (rightTransition < 0) rightTransition = x;
                }
                priorCovered = covered;
            }
            const float hardwareDepthCenter = byteLuminance(parityDepth.second, 32, 32);
            const float hardwareDepthRight = byteLuminance(parityDepth.second, 42, 31);
            const float hardwareDepthSphere = byteLuminance(parityDepth.second, 32, 45);
            check("hardware edge coverage matches measured legacy transitions",
                  parityDepth.first && std::abs(leftTransition - 8) <= 2 &&
                  std::abs(rightTransition - 53) <= 2);
            check("hardware depth probes preserve measured legacy ordering",
                  hardwareDepthCenter > hardwareDepthRight &&
                  hardwareDepthRight > hardwareDepthSphere &&
                  byteLuminance(parityDepth.second, 2, 2) == 0.0f);

            FRenderScene oneLightParity = parityScene;
            oneLightParity.pointLights.resize(1);
            const auto oneLightHardware = renderFrame(oneLightParity, quality);
            const auto twoLightHardware = renderFrame(parityScene, quality);
            const float measuredLegacySecondLightDelta = 0.676912f - 0.490377f;
            const float hardwareSecondLightDelta =
                byteLuminance(twoLightHardware.second, 32, 32) -
                byteLuminance(oneLightHardware.second, 32, 32);
            check("hardware additive light delta matches measured legacy semantics",
                  oneLightHardware.first && twoLightHardware.first &&
                  hardwareSecondLightDelta > 0.02f &&
                  std::fabs(hardwareSecondLightDelta - measuredLegacySecondLightDelta) < 0.25f);

            Material parityChecker;
            parityChecker.baseColor = glm::vec3(1.0f);
            parityChecker.ao = 0.2f;
            parityChecker.texWidth = 2;
            parityChecker.texHeight = 2;
            parityChecker.texChannels = 3;
            parityChecker.diffuseTexPath = "baseline://checker";
            parityChecker.texData = {
                255, 255, 255, 20, 20, 20,
                20, 20, 20, 255, 255, 255,
            };
            FResolvedRenderMaterial parityCheckerResolved;
            parityCheckerResolved.source = &parityChecker;
            parityCheckerResolved.baseColor = parityChecker.baseColor;
            parityCheckerResolved.ao = parityChecker.ao;
            FRenderScene checkerParityScene = parityScene;
            checkerParityScene.meshes.front().materialOverride = parityCheckerResolved;
            checkerParityScene.meshes.front().uvTiling = glm::vec2(2.0f);
            parityChecker.wrapMode = EWrapMode::Repeat;
            const auto checkerRepeatHardware = renderFrame(checkerParityScene, quality);
            parityChecker.wrapMode = EWrapMode::Clamp;
            const auto checkerClampHardware = renderFrame(checkerParityScene, quality);
            const double checkerHardwareAbs =
                static_cast<double>(imageDifference(checkerRepeatHardware.second,
                                                    checkerClampHardware.second)) / 255.0;
            constexpr double measuredLegacyCheckerAbs = 220.209557;
            check("hardware checker repetition matches measured legacy semantic delta",
                  checkerRepeatHardware.first && checkerClampHardware.first &&
                  checkerHardwareAbs > 20.0 &&
                  std::fabs(checkerHardwareAbs - measuredLegacyCheckerAbs) < 220.0);

            FRenderScene alternateHardwareEnvironment = parityScene;
            alternateHardwareEnvironment.environment.horizon =
                glm::vec3(0.7f, 0.03f, 0.02f);
            alternateHardwareEnvironment.environment.zenith =
                glm::vec3(0.02f, 0.1f, 0.75f);
            alternateHardwareEnvironment.environment.exponent = 2.0f;
            const auto originalEnvironmentHardware = renderFrame(parityScene, quality);
            const auto alternateEnvironmentHardware =
                renderFrame(alternateHardwareEnvironment, quality);
            const float proceduralBackgroundDelta = std::fabs(
                byteLuminance(originalEnvironmentHardware.second, 2, 2) -
                byteLuminance(alternateEnvironmentHardware.second, 2, 2));
            const float proceduralGeometryDelta = std::fabs(
                byteLuminance(originalEnvironmentHardware.second, 32, 32) -
                byteLuminance(alternateEnvironmentHardware.second, 32, 32));
            check("hardware procedural environment follows measured legacy deltas",
                  originalEnvironmentHardware.first && alternateEnvironmentHardware.first &&
                  std::fabs(proceduralBackgroundDelta - 0.237586f) < 0.25f &&
                  std::fabs(proceduralGeometryDelta - 0.074633f) < 0.15f);

            const char* parityHDRPath = "task8_parity_environment.tmp.hdr";
            {
                std::ofstream hdr(parityHDRPath, std::ios::binary);
                hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
                const unsigned char rgbe[16] = {
                    240, 20, 10, 129, 10, 220, 30, 129,
                    15, 30, 240, 129, 210, 180, 20, 129,
                };
                hdr.write(reinterpret_cast<const char*>(rgbe), sizeof(rgbe));
            }
            FRenderScene hdriParityScene = parityScene;
            hdriParityScene.environment.skyPath = parityHDRPath;
            const auto hdriParityHardware = renderFrame(hdriParityScene, quality);
            const float hdriBackgroundDelta = std::fabs(
                byteLuminance(originalEnvironmentHardware.second, 2, 2) -
                byteLuminance(hdriParityHardware.second, 2, 2));
            const float hdriGeometryDelta = std::fabs(
                byteLuminance(originalEnvironmentHardware.second, 32, 32) -
                byteLuminance(hdriParityHardware.second, 32, 32));
            check("hardware HDRI background tracks measured legacy behavior",
                  hdriParityHardware.first &&
                  std::fabs(hdriBackgroundDelta - 0.053053f) < 0.25f);
            check("hardware HDRI extends measured zero legacy geometry delta",
                  hdriGeometryDelta > 0.01f);
            std::remove(parityHDRPath);

            FSceneRenderer worldRenderer;
            worldRenderer.Init();
            FRenderTarget viewport = FRenderTarget::TextureViewport(
                *worldRenderer.Device(), 64, 64, ContextGeneration());
            FBackendSelection backend;

            backend.selected = ERayBackendKind::OpenGLCompatible;


            const bool routed = worldRenderer.Render(
                *fixtureWorld, fixtureCamera, viewport,
                ResolveRenderFeatures(FRenderFeatures{}, 2, std::nullopt, fixtureWorld->GetScene().renderOverrides).features, quality, backend,
                ContextGeneration());
            const std::vector<float> cpuSentinel = {0.25f, 0.5f, 0.75f};
            fixtureWorld->GetScene().outputImage = cpuSentinel;
            const bool routedAgain = worldRenderer.Render(
                *fixtureWorld, fixtureCamera, viewport,
                ResolveRenderFeatures(FRenderFeatures{}, 2, std::nullopt, fixtureWorld->GetScene().renderOverrides).features, quality, backend,
                ContextGeneration());
            FRenderFeatures rtFeatures = ResolveRenderFeatures(FRenderFeatures{}, 2, std::nullopt, fixtureWorld->GetScene().renderOverrides).features;
            rtFeatures.rayTracing = true;
            const bool routedWithPendingRT = worldRenderer.Render(
                *fixtureWorld, fixtureCamera, viewport, rtFeatures, quality,
                backend, ContextGeneration());
            std::vector<unsigned char> routedPixels(64u * 64u * 3u);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, viewport.Identity());
            glReadPixels(0, 0, 64, 64, GL_RGB, GL_UNSIGNED_BYTE, routedPixels.data());
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            check("normal FSceneRenderer routes fixture through hardware output",
                  routed && routedAgain && routedWithPendingRT &&
                  imageEnergy(routedPixels) > 1000u &&
                  fixtureWorld->GetScene().outputImage == cpuSentinel);
            const float routedCenter =
                (routedPixels[(32u * 64u + 32u) * 3u] * 0.2126f +
                 routedPixels[(32u * 64u + 32u) * 3u + 1] * 0.7152f +
                 routedPixels[(32u * 64u + 32u) * 3u + 2] * 0.0722f) / 255.0f;
            const float routedCorner =
                (routedPixels[0] * 0.2126f + routedPixels[1] * 0.7152f +
                 routedPixels[2] * 0.0722f) / 255.0f;
            check("hardware probes remain within semantic legacy tolerances",
                  std::fabs(routedCenter - 0.676912f) < 0.25f &&
                  std::fabs(routedCorner - 0.595910f) < 0.20f);
            const FWorldRendererStats& normalStats = worldRenderer.Stats();
            check("normal renderer keeps CPU work at zero and schedules one ray backend call",
                  normalStats.hardwareGBufferPasses == 3u &&
                  normalStats.rasterLightingPasses == 3u &&
                  normalStats.presentPasses == 3u &&
                  normalStats.rayResourceAllocations > 0u &&
                  normalStats.rayBackendCalls == 1u &&
                  normalStats.cpuFramebufferGenerations == 0u &&
                  normalStats.cpuReadbacks == 0u &&
                  normalStats.cpuFramebufferUploads == 0u);
            worldRenderer.Shutdown();
        }
        {
            UMesh unitMesh;
            unitMesh.vertices = {
                {glm::vec3(-2.0f, -2.0f, 0.0f), glm::normalize(glm::vec3(-0.6f, 0.0f, 0.8f)), glm::vec2(0.0f)},
                {glm::vec3(2.0f, -2.0f, 0.0f), glm::normalize(glm::vec3(0.6f, 0.0f, 0.8f)), glm::vec2(0.0f)},
                {glm::vec3(0.0f, 2.0f, 0.0f), glm::normalize(glm::vec3(0.0f, 0.6f, 0.8f)), glm::vec2(0.0f)},
            };
            unitMesh.indices = {0, 1, 2};
            unitMesh.FinalizeGeometry();
            UMesh nonunitMesh;
            nonunitMesh.vertices = unitMesh.vertices;
            nonunitMesh.vertices[0].normal *= 2.0f;
            nonunitMesh.indices = unitMesh.indices;
            nonunitMesh.FinalizeGeometry();

            FRenderScene normalScene = scene;
            normalScene.meshes.front().shadingModel = ERenderShadingModel::Phong;
            normalScene.pointLights = {{glm::vec3(2.0f, 3.0f, -3.0f), glm::vec3(8.0f)}};
            normalScene.meshes.front().mesh = &nonunitMesh;
            const auto nonunit = renderFrame(normalScene, quality);
            normalScene.meshes.front().mesh = &unitMesh;
            const auto unit = renderFrame(normalScene, quality);

            const std::size_t extension = outputPath.find_last_of('.');
            const std::size_t separator = outputPath.find_last_of("/\\");
            const std::string stem = extension != std::string::npos &&
                (separator == std::string::npos || extension > separator)
                ? outputPath.substr(0, extension) : outputPath;
            auto writeNormalImage = [&](const std::string& path,
                                        const std::vector<unsigned char>& image)
            {
                std::ofstream ppm(path, std::ios::binary);
                ppm << "P6\n64 64\n255\n";
                for (int y = 63; y >= 0; --y)
                    ppm.write(reinterpret_cast<const char*>(image.data() + y * 64 * 3), 64 * 3);
                return static_cast<bool>(ppm);
            };
            const bool imagesWritten =
                writeNormalImage(stem + "_phong_nonunit.ppm", nonunit.second) &&
                writeNormalImage(stem + "_phong_unit.ppm", unit.second);
            bool interiorMatches = true;
            for (int y = 27; y <= 35; ++y)
                for (int x = 28; x <= 36; ++x)
                    for (int channel = 0; channel < 3; ++channel)
                    {
                        const std::size_t index = (y * 64u + x) * 3u + channel;
                        interiorMatches = interiorMatches && std::abs(
                            static_cast<int>(nonunit.second[index]) -
                            static_cast<int>(unit.second[index])) <= 1;
                    }
            check("Phong interpolated normals ignore input magnitude",
                  nonunit.first && unit.first && imagesWritten && interiorMatches);
        }
        {
            std::ofstream ppm(outputPath, std::ios::binary);
            ppm << "P6\n64 64\n255\n";
            for (int y = 63; y >= 0; --y)
                ppm.write(reinterpret_cast<const char*>(pixels.data() + y * 64 * 3), 64 * 3);
            check("lighting PPM written", static_cast<bool>(ppm));
        }
        check("lighting pass leaves no GL error", glGetError() == GL_NO_ERROR);
        lighting.Shutdown();
        std::printf("=== raster lighting gates: %d passed, %d failed ===\n", passed, failed);
        return failed == 0 ? 0 : 1;
    }
};

static int RunRasterLightingGates(const std::string& outputPath)
{
    FRasterLightingSelfTestApp app;
    if (!app.Init(64, 64, "Raster Lighting Self-Test")) return 2;
    return app.RunGates(outputPath);
}

// Fault injection stays in the test harness: real shader/program allocation,
// but one real link-status query reports failure, like a driver/linker failure.
static PFNGLGETPROGRAMIVPROC developerOriginalGetProgramiv = nullptr;
static GLuint developerRejectedProgram = 0;
static GLuint developerRejectedShaders[2] = {};
#ifdef _WIN32
static void __stdcall
#else
static void
#endif
RejectFirstDeveloperLink(GLuint program, GLenum pname, GLint* value)
{
    developerOriginalGetProgramiv(program,pname,value);
    if (pname == GL_LINK_STATUS && developerRejectedProgram == 0)
    {
        developerRejectedProgram=program;
        GLsizei attached=0;
        glGetAttachedShaders(program,2,&attached,developerRejectedShaders);
        *value=GL_FALSE;
    }
}
class FScopedRejectedDeveloperLink
{
public:
    FScopedRejectedDeveloperLink()
    {
        developerRejectedProgram=0;
        developerRejectedShaders[0]=developerRejectedShaders[1]=0;
        developerOriginalGetProgramiv=__glewGetProgramiv;
        __glewGetProgramiv=RejectFirstDeveloperLink;
    }
    ~FScopedRejectedDeveloperLink() { __glewGetProgramiv=developerOriginalGetProgramiv; }
};

// Enforce the baseline GL 3.3 read-buffer completeness rule even on a newer
// driver that relaxes it. Delegate every valid FBO to the actual driver.
static PFNGLCHECKFRAMEBUFFERSTATUSPROC strictOriginalFramebufferStatus = nullptr;
static GLenum __stdcall StrictGL33FramebufferStatus(GLenum target)
{
    GLint read = 0, objectType = GL_NONE;
    glGetIntegerv(GL_READ_BUFFER, &read);
    if (read != GL_NONE) {
        glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, read,
            GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &objectType);
        if (objectType == GL_NONE) return GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER;
    }
    return strictOriginalFramebufferStatus(target);
}

class FHostileUploadFixture
{
public:
    GLuint buffer = 0, texture = 0;
    const GLenum fields[6] = {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH,
        GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS,
        GL_UNPACK_SKIP_IMAGES};
    const GLint values[6] = {8, 17, 19, 3, 5, 7};
    FHostileUploadFixture()
    {
        glGenBuffers(1, &buffer);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
        unsigned char bytes[16] = {};
        glBufferData(GL_PIXEL_UNPACK_BUFFER, sizeof(bytes), bytes, GL_STATIC_DRAW);
        glGenTextures(1, &texture);
        Set();
    }
    void Set()
    {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
        for (int i = 0; i < 6; ++i) glPixelStorei(fields[i], values[i]);
        glActiveTexture(GL_TEXTURE12);
        glBindTexture(GL_TEXTURE_2D, texture);
    }
    bool Preserved()
    {
        GLint value = 0;
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &value);
        bool okay = value == static_cast<GLint>(buffer);
        for (int i = 0; i < 6; ++i) {
            glGetIntegerv(fields[i], &value); okay &= value == values[i];
        }
        glGetIntegerv(GL_ACTIVE_TEXTURE, &value); okay &= value == GL_TEXTURE12;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
        return okay && value == static_cast<GLint>(texture);
    }
    static bool NoError()
    {
        bool okay = true;
        for (int i = 0; i < 32; ++i) {
            if (glGetError() == GL_NO_ERROR) return okay;
            okay = false;
        }
        return false;
    }
    ~FHostileUploadFixture()
    {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        for (int i = 0; i < 6; ++i) glPixelStorei(fields[i], i == 0 ? 4 : 0);
        glActiveTexture(GL_TEXTURE12); glBindTexture(GL_TEXTURE_2D, 0);
        glDeleteTextures(1, &texture); glDeleteBuffers(1, &buffer);
        glActiveTexture(GL_TEXTURE0);
        NoError();
    }
};

// Observe the real atlas upload boundary, including 3D-only IMAGE_HEIGHT and
// SKIP_IMAGES (2D readback alone cannot detect those fields). Always call GL.
static PFNGLTEXIMAGE3DPROC originalAtlasUpload = nullptr;
static unsigned atlasUploadCalls = 0, invalidAtlasUnpack = 0;
static void __stdcall ObserveAtlasUpload(GLenum target, GLint level, GLint internal,
    GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format,
    GLenum type, const void* pixels)
{
    ++atlasUploadCalls;
    const GLenum queries[] = {GL_PIXEL_UNPACK_BUFFER_BINDING, GL_UNPACK_ALIGNMENT,
        GL_UNPACK_ROW_LENGTH, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_PIXELS,
        GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_IMAGES};
    for (int i = 0; i < 7; ++i) {
        GLint value = 0; glGetIntegerv(queries[i], &value);
        if (value != (i == 1 ? 1 : 0)) ++invalidAtlasUnpack;
    }
    originalAtlasUpload(target, level, internal, width, height, depth, border, format, type, pixels);
}

static bool MatchesRayEvidence(ERayBackendKind selected, ERayBackendKind active,
                               std::uint64_t rayDraws, const std::string& reason)
{
    return active != ERayBackendKind::None &&
        (active == selected ||
         (selected == ERayBackendKind::OpenGLCompute && active == ERayBackendKind::OpenGLCompatible &&
          rayDraws > 0 && reason.find("OpenGL 4.3 initialization failed") != std::string::npos));
}

class FRayEffectsSelfTestApp final : public Engine
{
public:
    int RunGates(const std::string& outputPath)
    {
        glfwHideWindow(window_);
        int passed = 0, failed = 0;
        auto check = [&](const char* label, bool result)
        {
            std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
            result ? ++passed : ++failed;
        };
        std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(0.8f)));
        std::unique_ptr<UMesh> plane(UMesh::GeneratePlane(glm::vec2(8.0f)));
        Material cubeMaterial;
        cubeMaterial.baseColor = glm::vec3(0.75f, 0.18f, 0.1f);


        cubeMaterial.roughness = 0.20000000f;
        cubeMaterial.emissive = glm::vec3(0.10f, 0.15f, 0.05f);
        Material planeMaterial;
        planeMaterial.baseColor = glm::vec3(0.25f, 0.55f, 0.25f);
        planeMaterial.roughness = 1.0f;

        const auto resolved = ResolveRenderMaterial;
        FRenderScene scene;
        scene.camera.nearDistance = 0.1f;
        scene.camera.left = scene.camera.bottom = -0.1f;
        scene.camera.rightPlane = scene.camera.top = 0.1f;
        scene.environment.horizon = glm::vec3(0.08f, 0.12f, 0.22f);
        scene.environment.zenith = glm::vec3(0.55f, 0.7f, 0.95f);
        scene.pointLights = {{glm::vec3(2.5f, 4.0f, -3.0f), glm::vec3(1.0f)}};
        FRenderMeshInstance cubeInstance;
        cubeInstance.mesh = cube.get();
        cubeInstance.modelTransform = glm::translate(glm::mat4(1.0f),
            glm::vec3(0.0f, -0.1f, -5.0f));
        cubeInstance.normalTransform = glm::mat3(1.0f);
        cubeInstance.materialOverride = resolved(cubeMaterial);
        cubeInstance.materialOverrideIdentity = 1;
        cubeInstance.objectIdentity = 1;
        scene.meshes.push_back(cubeInstance);
        FRenderMeshInstance planeInstance;
        planeInstance.mesh = plane.get();
        planeInstance.modelTransform = glm::translate(glm::mat4(1.0f),
            glm::vec3(0.0f, -1.0f, -5.0f));
        planeInstance.normalTransform = glm::mat3(1.0f);
        planeInstance.materialOverride = resolved(planeMaterial);
        planeInstance.materialOverrideIdentity = 2;
        planeInstance.objectIdentity = 2;
        scene.meshes.push_back(planeInstance);

        FRHIMeshUploadAdapter adapter;
        UGPUMeshCache meshCache(adapter);
        UHardwareGBuffer gbuffer;
        UHardwareRasterizer rasterizer;
        FOpenGLDevice lightingDevice(ContextGeneration());
        URasterLightingPass lighting;
        UHybridPresentationPass presentation;
        UGL33RayTracingBackend rays;
        FRenderQuality quality;
        quality.giSamples = 2;
        quality.giBounces = 2;
        quality.shadowSamples = 2;
        quality.shadowSoftness = 0.03f;
        std::string diagnostic;
        check("ray-effects lighting initializes", lighting.Init(ContextGeneration(), lightingDevice, &diagnostic));
        check("ray-effects presentation initializes",
              presentation.Init(ContextGeneration(), lightingDevice, &diagnostic) &&
              presentation.Resize(64, 64, ContextGeneration(), &diagnostic));
        auto invalidRayMesh = [&](UMesh& mesh)
        {
            FRenderScene invalidScene;
            FRenderMeshInstance invalidInstance;
            invalidInstance.mesh = &mesh;
            invalidScene.meshes.push_back(invalidInstance);
            FRaySceneCache validationCache;
            return validationCache.Prepare(invalidScene);
        };
        UMesh emptyVertexMesh;
        emptyVertexMesh.indices = {0, 0, 0};
        const FPackedRayScene& emptyVertexPacked = invalidRayMesh(emptyVertexMesh);
        check("ray packing rejects indices with an empty vertex array actionably",
              !emptyVertexPacked.valid &&
              emptyVertexPacked.diagnostic.find("vertices") != std::string::npos);
        UMesh partialTriangleMesh;
        partialTriangleMesh.vertices.resize(3);
        partialTriangleMesh.indices = {0, 1};
        const FPackedRayScene& partialTrianglePacked = invalidRayMesh(partialTriangleMesh);
        check("ray packing rejects non-triangle index counts actionably",
              !partialTrianglePacked.valid &&
              partialTrianglePacked.diagnostic.find("multiple of three") !=
                  std::string::npos);
        UMesh outOfBoundsMesh;
        outOfBoundsMesh.vertices.resize(3);
        outOfBoundsMesh.indices = {0, 1, 3};
        const FPackedRayScene& outOfBoundsPacked = invalidRayMesh(outOfBoundsMesh);
        check("ray packing rejects out-of-bounds indices actionably",
              !outOfBoundsPacked.valid &&
              outOfBoundsPacked.diagnostic.find("out of bounds") !=
                  std::string::npos);

        std::unique_ptr<UMesh> materialMesh(
            UMesh::GenerateCube(glm::vec3(0.5f)));
        Material materialSlot0;
        materialSlot0.baseColor = glm::vec3(0.9f, 0.05f, 0.05f);
        Material materialSlot1;
        materialSlot1.baseColor = glm::vec3(0.05f, 0.9f, 0.05f);
        materialSlot1.texWidth = materialSlot1.texHeight = 2;
        materialSlot1.texChannels = 3;
        materialSlot1.diffuseTexPath = "memory://ray-secondary-checker";
        materialSlot1.texData = {
            20, 40, 255, 20, 40, 255,
            20, 40, 255, 20, 40, 255,
        };
        materialMesh->materials = {materialSlot0, materialSlot1};
        materialMesh->triMaterial.assign(12, 0u);
        materialMesh->triMaterial[10] = materialMesh->triMaterial[11] = 1u;
        materialMesh->FinalizeGeometry();
        FRenderMeshInstance materialInstance;
        materialInstance.mesh = materialMesh.get();
        materialInstance.materialSlots = {
            resolved(materialMesh->materials[0]),
            resolved(materialMesh->materials[1]),
        };
        materialInstance.materialSlotIdentities = {1u, 2u};
        materialInstance.triangleMaterialSlots = &materialMesh->triMaterial;
        materialInstance.triangleMaterialSlotCount = materialMesh->triMaterial.size();
        materialInstance.objectIdentity = 400u;
        FRenderScene materialScene;
        materialScene.meshes.push_back(materialInstance);
        materialScene.materialsByIdentity = materialInstance.materialSlots;
        FRaySceneCache materialCache;
        const FPackedRayScene firstMaterialPack = materialCache.Prepare(materialScene);
        materialScene.meshes.front().materialSlots[1].specular = .25f;
        const auto& specularPack = materialCache.Prepare(materialScene);
        FRaySceneCache glCache(ERHIBackend::OpenGL);
        const auto& glPack = glCache.Prepare(materialScene);
        check("specular-only edit repacks Vulkan scalar and GL ks without changing BLAS",
              specularPack.materialRevision != firstMaterialPack.materialRevision &&
              specularPack.blasRevision == firstMaterialPack.blasRevision &&
              specularPack.materialTexels.at(9).w == .25f &&
              glm::vec3(glPack.materialTexels.at(10)) == glm::vec3(.02f));
        check("ray packing preserves every slot and textured secondary metadata",
              firstMaterialPack.valid && firstMaterialPack.materialCount == 2 &&
              firstMaterialPack.textureLayerCount == 1 &&
              firstMaterialPack.triangleTexels.size() == 12u * 10u);
        check("ray atlas resamples each texture across the full normalized layer",
              firstMaterialPack.textureWidth == 2 &&
              firstMaterialPack.textureHeight == 2 &&
              firstMaterialPack.materialTexels.size() == 2u * 8u &&
              firstMaterialPack.textureArrayRGBA.size() == 2u * 2u * 4u &&
              firstMaterialPack.materialTexels[13].x == -1.0f &&
              firstMaterialPack.materialTexels[13].y == -1.0f &&
              firstMaterialPack.primaryOpticsTexels.size() == 4u);
        check("closed-volume validity is packed per ray instance",
              firstMaterialPack.instanceTexels.size() == 7u &&
              firstMaterialPack.instanceTexels[5].w == 1.0f);
        const std::uint64_t materialBLASRevision = firstMaterialPack.blasRevision;
        const std::uint64_t materialInstanceRevision =
            firstMaterialPack.instanceRevision;
        const std::uint64_t materialRevision = specularPack.materialRevision;
        materialScene.meshes.front().materialSlots[1].baseColor =
            glm::vec3(0.05f, 0.05f, 0.95f);
        const FPackedRayScene changedMaterialPack =
            materialCache.Prepare(materialScene);
        check("non-first material-slot edits update material data without BLAS rebuild",
              changedMaterialPack.blasRevision == materialBLASRevision &&
              changedMaterialPack.instanceRevision == materialInstanceRevision &&
              changedMaterialPack.materialRevision != materialRevision);
        const std::uint64_t changedMaterialRevision =
            changedMaterialPack.materialRevision;
        materialMesh->materials[1].MarkRuntimeDirty();
        materialScene.meshes.front().materialSlots[1].runtimeRevision =
            materialMesh->materials[1].RuntimeRevision();
        const FPackedRayScene revisionOnlyMaterialPack =
            materialCache.Prepare(materialScene);
        check("runtime-only material revisions repack ray texture storage",
              revisionOnlyMaterialPack.materialRevision !=
                  changedMaterialRevision);
        auto& mappedSlot = materialMesh->materials[1];
        for (auto* pixels : {&mappedSlot.normalPixels, &mappedSlot.ormPixels, &mappedSlot.emissivePixels}) {
            pixels->width = pixels->height = 1; pixels->channels = 3; pixels->data = {128, 64, 192};
        }
        mappedSlot.MarkRuntimeDirty();
        materialScene.meshes.front().materialSlots[1].runtimeRevision = mappedSlot.RuntimeRevision();
        const FPackedRayScene mapsPack = materialCache.Prepare(materialScene);
        const auto decodeSrgb = [](unsigned char b) {
            const float v = b / 255.f;
            return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
        };
        const auto& layers = mapsPack.materialTexels[13];
        const std::size_t layerBytes = static_cast<std::size_t>(mapsPack.textureWidth) * mapsPack.textureHeight * 4;
        const bool layerIndicesValid = layers.x == 1.f && layers.y == 2.f && layers.z == 3.f && mapsPack.textureLayerCount == 4;
        bool rayMapColors = layerIndicesValid && mapsPack.textureArrayRGBA.size() == layerBytes * 4;
        if (rayMapColors) {
            for (int c = 0; c < 3; ++c) {
                const unsigned char authored[] = {128, 64, 192};
                rayMapColors &= std::abs(decodeSrgb(mapsPack.textureArrayRGBA[layerBytes + c]) - authored[c] / 255.f) < .005f;
                rayMapColors &= std::abs(decodeSrgb(mapsPack.textureArrayRGBA[2 * layerBytes + c]) - authored[c] / 255.f) < .005f;
                rayMapColors &= mapsPack.textureArrayRGBA[3 * layerBytes + c] == authored[c];
            }
        }
        check("ray atlas preserves map slots, linear normal/ORM and sRGB emissive", rayMapColors);
        check("Vulkan ray triangles retain the vertex tangent basis",
              mapsPack.triangleTexels.size() >= 10 &&
              mapsPack.triangleTexels[7] == materialMesh->vertices[materialMesh->indices[0]].tangent);
        materialScene.meshes.front().materialOverride =
            materialScene.meshes.front().materialSlots[0];
        materialScene.meshes.front().materialOverrideIdentity = 499u;
        const FPackedRayScene overrideMaterialPack =
            materialCache.Prepare(materialScene);
        check("component override collapses triangle slots to one exact material identity",
              overrideMaterialPack.materialCount == 1 &&
              overrideMaterialPack.instanceIdentityTexels.size() == 1u &&
              overrideMaterialPack.instanceIdentityTexels[0].z == 1u &&
              overrideMaterialPack.instanceIdentityTexels[0].w == 1u);
        const glm::vec3 incident = glm::normalize(glm::vec3(0.6f, 0.0f, -0.8f));
        const glm::vec3 bent = glm::refract(incident, glm::vec3(0.0f, 0.0f, 1.0f),
                                            1.0f / 1.52f);
        check("glass IOR 1.52 bends the continuation through entry/exit",
              std::fabs(bent.x) < std::fabs(incident.x) && bent.z < 0.0f);
        check("grazing dielectric Fresnel exceeds normal incidence",
              SchlickFresnel(0.1f, 1.0f, 1.52f) >
                  SchlickFresnel(1.0f, 1.0f, 1.52f));
        check("glass-to-air critical angle produces total internal reflection",
              glm::length(glm::refract(glm::normalize(glm::vec3(0.9f, 0.0f, 0.43589f)),
                  glm::vec3(0.0f, 0.0f, 1.0f), 1.52f)) < 0.0001f);
        check("reference-distance glass absorption equals authored transmittance",
              glm::all(glm::lessThan(glm::abs(BeerLambertFromTransmittance(
                  glm::vec3(0.5f, 0.25f, 0.75f), 2.0f, 2.0f) -
                  glm::vec3(0.5f, 0.25f, 0.75f)), glm::vec3(0.0001f))));
        std::unique_ptr<UMesh> openGlass(UMesh::GeneratePlane(glm::vec2(2.0f)));
        Material openGlassMaterial;
        openGlassMaterial.blendMode = EMaterialBlendMode::Translucent;
        openGlassMaterial.rayTracedGlass = true;
        openGlassMaterial.opacity = 0.0f;
        FRenderMeshInstance openGlassInstance;
        openGlassInstance.mesh = openGlass.get();
        openGlassInstance.materialOverride = resolved(openGlassMaterial);
        openGlassInstance.materialOverrideIdentity = 1u;
        openGlassInstance.objectIdentity = 1u;
        FRenderScene openGlassScene;
        openGlassScene.meshes.push_back(openGlassInstance);
        openGlassScene.materialsByIdentity.push_back(*openGlassInstance.materialOverride);
        FRaySceneCache openGlassCache;
        const FPackedRayScene& openGlassPack = openGlassCache.Prepare(openGlassScene);
        check("open-mesh glass fixture is classified open",
              !IsClosedTriangleMesh(*openGlass));
        check("open-mesh glass retains translucent packing",
              openGlassPack.valid && openGlassPack.materialTexels.size() == 8u &&
              openGlassPack.materialTexels[7].z == 1.0f &&
              openGlassPack.instanceTexels.size() == 7u &&
              openGlassPack.instanceTexels[5].w == 0.0f);
        check("open-mesh glass selects deterministic reflection fallback diagnostic",
              openGlassPack.warnings.size() == 1u &&
              openGlassPack.warnings.front().find("reflection fallback") != std::string::npos);
        check("ray effects shader is initially lazy", !rays.Stats().resourceAllocations &&
              !rays.Stats().renderCalls && !rays.Stats().sceneUploads);
        check("ray-effects G-buffer allocated",
              gbuffer.Resize(64, 64, ContextGeneration()));
        meshCache.BeginFrame();
        const bool prepared = lighting.PrepareEnvironment(
            scene, ContextGeneration(), &diagnostic);
        const bool geometry = prepared && rasterizer.RenderGeometry(
            scene, quality, meshCache, gbuffer, ContextGeneration(), &diagnostic);
        meshCache.ReleaseUnused();
        check("ray-effects scene has hardware primary visibility", geometry);
        std::vector<float> primaryCoverageBefore(64u * 64u * 4u);
        std::vector<float> primaryDepthBefore(64u * 64u);
        std::vector<std::uint32_t> primaryIdentityBefore(64u * 64u * 4u);
        glBindTexture(GL_TEXTURE_2D,
            gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage)->NativeHandle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT,
            primaryCoverageBefore.data());
        glBindTexture(GL_TEXTURE_2D, gbuffer.DepthTexture()->NativeHandle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT,
            primaryDepthBefore.data());
        glBindTexture(GL_TEXTURE_2D,
            gbuffer.TextureResource(EHardwareGBufferSemantic::Identity)->NativeHandle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT,
            primaryIdentityBefore.data());
        glBindTexture(GL_TEXTURE_2D, 0);

        FRenderTarget target = FRenderTarget::DefaultFramebuffer(
            64, 64, ContextGeneration());
        auto renderLighting = [&](const FRenderScene& frameScene, const FRayEffectOutputs& effects) {
            return presentation.HDRResource() && TestRenderLighting(lighting, lightingDevice,
                frameScene, quality, gbuffer, *presentation.HDRResource(), diagnostic, effects);
        };
        auto captureLighting = [&](const FRayEffectOutputs& effects)
        {
            std::vector<unsigned char> pixels(64u * 64u * 3u);
            const bool lit = renderLighting(scene, effects);
            const bool bound = target.Begin();
            const bool okay = bound && lit &&
                presentation.Present(*presentation.HDRResource(), target, quality, 64, 64, &diagnostic);
            if (!okay && !diagnostic.empty())
                std::fprintf(stderr, "ray lighting: %s\n", diagnostic.c_str());
            if (okay) glReadPixels(0, 0, 64, 64, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
            if (bound) target.End();
            return std::make_pair(okay, pixels);
        };
        const auto rasterOnlyA = captureLighting({});
        const auto rasterOnlyB = captureLighting({});
        check("RT off preserves raster-only bytes", rasterOnlyA.first &&
              rasterOnlyB.first && rasterOnlyA.second == rasterOnlyB.second &&
              rays.Stats().resourceAllocations == 0 && rays.Stats().renderCalls == 0);
        FRayEffectOutputs unusedShadowMask;
        unusedShadowMask.shadowMaskTarget =
            FRenderOutputView{999999u, 1, 1, true};
        const auto invalidShadowFallback = captureLighting(unusedShadowMask);
        check("an invalid shadow mask preserves raster-only lighting",
              invalidShadowFallback.first &&
              invalidShadowFallback.second == rasterOnlyA.second);

        auto constantHDRTexture = [](const glm::vec4& value)
        {
            std::vector<glm::vec4> pixels(64u * 64u, value);
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 64, 64, 0,
                GL_RGBA, GL_FLOAT, pixels.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            return texture;
        };
        const glm::vec3 giRadiance(0.08f, 0.04f, 0.12f);
        const glm::vec3 opticalRGB(0.03f, 0.06f, 0.09f);
        const GLuint controlledTextures[] = {
            constantHDRTexture(glm::vec4(giRadiance, 1.0f)),
            constantHDRTexture(glm::vec4(opticalRGB, 0.5f)),
            constantHDRTexture(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)),
        };
        FRayEffectOutputs controlledEffects;
        controlledEffects.globalIlluminationTarget = FRenderOutputView{controlledTextures[0], 64, 64, true};
        controlledEffects.opticalContributionTarget = FRenderOutputView{controlledTextures[1], 64, 64, true};
        auto linearCenter = [&](const FRayEffectOutputs& effects)
        {
            const bool okay = renderLighting(scene, effects);
            return std::make_pair(okay, TestReadHDRPixel(*presentation.HDRResource(), 32, 32));
        };
        const auto directVisible = linearCenter(controlledEffects);
        controlledEffects.shadowMaskTarget = FRenderOutputView{controlledTextures[2], 64, 64, true};
        const auto directFullyShadowed = linearCenter(controlledEffects);
        const auto emissive = glm::vec3(TestReadHDRPixel(
            *gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive), 32, 32));
        const auto nearRGB = [](glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 0.002f; };
        check("GI replaces ambient, while optics weight the lighting and preserve emissive and alpha",
              directFullyShadowed.first && glm::length(emissive) > 0.1f &&
              nearRGB(glm::vec3(directFullyShadowed.second), emissive + 0.5f * giRadiance + opticalRGB) &&
              directFullyShadowed.second.a == 1.0f);
        check("ray visibility changes only direct lighting",
              directVisible.first && directFullyShadowed.first &&
              glm::length(glm::vec3(directVisible.second - directFullyShadowed.second)) > 0.001f);
        FRHITextureDesc invalidGI;
        invalidGI.width = invalidGI.height = 1;
        invalidGI.format = ERHIPixelFormat::RGBA16F;
        auto wrongSize = lightingDevice.CreateTexture(invalidGI);
        controlledEffects.globalIlluminationTarget.reset();
        const auto noGI = linearCenter(controlledEffects);
        controlledEffects.globalIlluminationResource = wrongSize.get();
        const auto failedGI = linearCenter(controlledEffects);
        check("invalid GI falls back to the same environment ambient",
              wrongSize && failedGI.first && noGI.first && failedGI.second == noGI.second);
        controlledEffects.opticalContributionTarget = FRenderOutputView{controlledTextures[1], 1, 1, true};
        const auto invalidOptics = linearCenter(controlledEffects);
        controlledEffects.opticalContributionTarget.reset();
        const auto noOptics = linearCenter(controlledEffects);
        check("invalid optics leave the HDR destination unchanged",
              invalidOptics.first && noOptics.first && invalidOptics.second == noOptics.second);
        glDeleteTextures(3, controlledTextures);

        auto execute = [&](bool shadows, bool gi, bool reflections,
                           FRayEffectOutputs& outputs)
        {
            FRayEffectInputs inputs;
            inputs.gbuffer = &gbuffer;
            inputs.scene = &scene;
            inputs.features.rayTracing = true;
            inputs.features.rayTracedShadows = shadows;
            inputs.features.rayTracedGI = gi;
            inputs.features.rayTracedReflections = reflections;
            inputs.features.rayTracedTranslucency = false;
            inputs.quality = quality;
            inputs.environmentTexture = lighting.EnvironmentTexture();
            inputs.width = 64;
            inputs.height = 64;
            inputs.contextGeneration = ContextGeneration();
            return rays.RenderEffects(inputs, outputs, &diagnostic);
        };
        auto readTarget = [](const std::optional<FRenderOutputView>& target,
                             GLenum format, int channels, int width = 64,
                             int height = 64)
        {
            std::vector<float> pixels(static_cast<std::size_t>(width) *
                static_cast<std::size_t>(height) *
                static_cast<std::size_t>(channels), 0.0f);
            if (target)
            {
                glBindTexture(GL_TEXTURE_2D,
                    static_cast<GLuint>(target->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, format, GL_FLOAT,
                              pixels.data());
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            return pixels;
        };
        auto readComputeTarget = [&](const std::optional<FRenderOutputView>& target,
                                     GLenum format, int channels, int width = 64,
                                     int height = 64)
        {
            // Shader image writes are made visible to CPU texture-transfer
            // commands explicitly; the production barrier remains scoped to
            // compositor texture sampling.
            glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
            return readTarget(target, format, channels, width, height);
        };
        auto nearImages = [](const std::vector<float>& a,
                             const std::vector<float>& b)
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
            {
                if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return false;
                const float tolerance = 0.015f +
                    0.025f * std::max(std::fabs(a[i]), std::fabs(b[i]));
                if (std::fabs(a[i] - b[i]) > tolerance) return false;
            }
            return true;
        };

        FRayEffectOutputs shadow;
        const std::uint64_t beforeShadowDraws = rays.Stats().rayDraws;
        const bool shadowOK = execute(true, false, false, shadow);
        std::vector<float> shadowPixels(64u * 64u * 4u, 0.0f);
        GLint shadowInternalFormat = 0;
        if (shadowOK && shadow.shadowMaskTarget)
        {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
            glBindTexture(GL_TEXTURE_2D,
                static_cast<unsigned>(shadow.shadowMaskTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, shadowPixels.data());
            glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT,
                &shadowInternalFormat);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        const auto shadowMinMax = std::minmax_element(
            shadowPixels.begin(), shadowPixels.end());
        check("shadows-only allocates and draws only shadow output", shadowOK &&
              shadow.shadowMaskTarget && !shadow.globalIlluminationTarget &&
              !shadow.opticalContributionTarget && rays.OwnedOutputTextureCount() == 1u &&
              shadowInternalFormat == GL_RGBA16F &&
              rays.Stats().rayDraws == beforeShadowDraws + 1u &&
              *shadowMinMax.first < 0.75f && *shadowMinMax.second > 0.95f);
        check("exact object/material identity avoids near self-hit acne",
              shadowOK && std::isfinite(*shadowMinMax.first) &&
              *shadowMinMax.first >= 0.0f && *shadowMinMax.second <= 1.0f &&
              *shadowMinMax.second > 0.95f);

        for (int layer = 0; layer < 16; ++layer) {
            auto sheet = planeInstance;
            sheet.modelTransform = glm::translate(glm::mat4(1.f), glm::vec3(0.f, -.5f + .25f * layer, -5.f));
            sheet.objectIdentity = 100u + static_cast<std::uint32_t>(layer);
            sheet.castShadow = false;
            scene.meshes.push_back(sheet);
        }
        FRayEffectOutputs manyNonCasters;
        const bool manyNonCastersOK = execute(true, false, false, manyNonCasters);
        const auto manyNonCasterPixels = readTarget(manyNonCasters.shadowMaskTarget, GL_RGBA, 4);
        check("many non-casting ray instances do not consume shadow traversal budget",
              manyNonCastersOK && nearImages(shadowPixels, manyNonCasterPixels));
        scene.meshes.resize(2);

        scene.meshes[0].castShadow = false;
        FRayEffectOutputs nonCastingShadow;
        const bool nonCastingOK = execute(true, false, false, nonCastingShadow);
        const auto nonCastingPixels = readTarget(nonCastingShadow.shadowMaskTarget, GL_RGBA, 4);
        const auto originalCaster = scene.meshes[0];
        scene.meshes.erase(scene.meshes.begin());
        FRayEffectOutputs absentCasterShadow;
        const bool absentCasterOK = execute(true, false, false, absentCasterShadow);
        const auto absentCasterPixels = readTarget(absentCasterShadow.shadowMaskTarget, GL_RGBA, 4);
        check("non-casting ray instance matches removing its shadow geometry",
              nonCastingOK && absentCasterOK && nearImages(nonCastingPixels, absentCasterPixels));
        scene.meshes.insert(scene.meshes.begin(), originalCaster);
        scene.meshes[0].castShadow = true;

        FRayEffectOutputs gi;
        const bool giOK = execute(false, true, false, gi);
        std::vector<float> giPixels(64u * 64u * 4u, 0.0f);
        if (giOK && gi.globalIlluminationTarget)
        {
            glBindTexture(GL_TEXTURE_2D,
                static_cast<unsigned>(gi.globalIlluminationTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, giPixels.data());
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        double giEnergy = 0.0;
        bool giFinite = true;
        for (std::size_t pixel = 0; pixel < giPixels.size() / 4u; ++pixel)
            for (int channel = 0; channel < 3; ++channel)
            {
                const float value = giPixels[pixel * 4u + static_cast<std::size_t>(channel)];
                giFinite = giFinite && std::isfinite(value);
                giEnergy += std::fabs(value);
            }
        check("GI-only allocates finite non-neutral GI", giOK &&
              !gi.shadowMaskTarget && gi.globalIlluminationTarget &&
              !gi.opticalContributionTarget && rays.OwnedOutputTextureCount() == 1u &&
              giFinite && giEnergy > 0.01);

        const auto savedPoints = scene.pointLights;
        scene.pointLights[0].attenuationRadius = 0.001f;
        FRayEffectOutputs boundedGI;
        const bool boundedRay = execute(false, true, false, boundedGI);
        const auto boundedPixels = readTarget(boundedGI.globalIlluminationTarget, GL_RGBA, 4);
        scene.pointLights.clear();
        FRayEffectOutputs absentGI;
        const bool absentRay = execute(false, true, false, absentGI);
        const auto absentPixels = readTarget(absentGI.globalIlluminationTarget, GL_RGBA, 4);
        check("ray GI receives zero point light outside its radius",
              boundedRay && absentRay && boundedPixels == absentPixels);
        scene.pointLights = savedPoints;

        FRayEffectOutputs reflection;
        const bool reflectionOK = execute(false, false, true, reflection);
        std::vector<float> reflectionPixels(64u * 64u * 4u, 0.0f);
        if (reflectionOK && reflection.opticalContributionTarget)
        {
            glBindTexture(GL_TEXTURE_2D,
                static_cast<unsigned>(reflection.opticalContributionTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, reflectionPixels.data());
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        double reflectionEnergy = 0.0;
        bool reflectionFinite = true;
        for (std::size_t pixel = 0; pixel < reflectionPixels.size() / 4u; ++pixel)
            for (int channel = 0; channel < 3; ++channel)
            {
                const float value = reflectionPixels[pixel * 4u + static_cast<std::size_t>(channel)];
                reflectionFinite = reflectionFinite && std::isfinite(value);
                reflectionEnergy += std::fabs(value);
            }
        check("reflections-only allocates finite non-neutral reflection", reflectionOK &&
              !reflection.shadowMaskTarget && !reflection.globalIlluminationTarget &&
              reflection.opticalContributionTarget && rays.OwnedOutputTextureCount() == 1u &&
              reflectionFinite && reflectionEnergy > 0.01);

        GLuint controlledHDRI = 0;
        const float hdriPixels[12] = {
            0.05f, 3.0f, 0.1f, 0.05f, 3.0f, 0.1f,
            0.05f, 3.0f, 0.1f, 0.05f, 3.0f, 0.1f,
        };
        glGenTextures(1, &controlledHDRI);
        glBindTexture(GL_TEXTURE_2D, controlledHDRI);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, 2, 2, 0, GL_RGB,
            GL_FLOAT, hdriPixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        FRayEffectInputs hdriInputs;
        hdriInputs.gbuffer = &gbuffer;
        hdriInputs.scene = &scene;
        hdriInputs.features.rayTracing = true;
        hdriInputs.features.rayTracedReflections = true;
        hdriInputs.quality = quality;
        hdriInputs.environmentTexture = controlledHDRI;
        hdriInputs.width = hdriInputs.height = 64;
        hdriInputs.contextGeneration = ContextGeneration();
        FRayEffectOutputs hdriReflection;
        std::vector<float> hdriReflectionPixels(reflectionPixels.size(), 0.0f);
        const bool hdriReflectionOK = rays.RenderEffects(
            hdriInputs, hdriReflection, &diagnostic);
        if (hdriReflectionOK && hdriReflection.opticalContributionTarget)
        {
            glBindTexture(GL_TEXTURE_2D, static_cast<unsigned>(
                hdriReflection.opticalContributionTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT,
                hdriReflectionPixels.data());
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        double hdriDifference = 0.0;
        for (std::size_t pixel = 0; pixel < reflectionPixels.size() / 4u; ++pixel)
            for (int channel = 0; channel < 3; ++channel)
                hdriDifference += std::fabs(reflectionPixels[pixel * 4u + channel] -
                    hdriReflectionPixels[pixel * 4u + channel]);
        check("reflection misses and secondary shading consume HDRI radiance",
              hdriReflectionOK && hdriReflection.opticalContributionTarget &&
              hdriDifference > 0.01);
        glDeleteTextures(1, &controlledHDRI);

        const float reflectiveRoughness = scene.meshes.front().materialOverride->roughness;
        scene.meshes.front().materialOverride->roughness = 1.0f;
        meshCache.BeginFrame();
        const bool matteGeometry = rasterizer.RenderGeometry(scene, quality, meshCache,
            gbuffer, ContextGeneration(), &diagnostic);
        meshCache.ReleaseUnused();
        FRayEffectOutputs matteReflection;
        const bool matteReflectionOK = matteGeometry &&
            execute(false, false, true, matteReflection);
        std::fill(reflectionPixels.begin(), reflectionPixels.end(), 0.0f);
        if (matteReflectionOK && matteReflection.opticalContributionTarget)
        {
            glBindTexture(GL_TEXTURE_2D,
                static_cast<unsigned>(matteReflection.opticalContributionTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, reflectionPixels.data());
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        reflectionEnergy = 0.0;
        for (std::size_t pixel = 0; pixel < reflectionPixels.size() / 4u; ++pixel)
            for (int channel = 0; channel < 3; ++channel)
                reflectionEnergy += std::fabs(reflectionPixels[
                    pixel * 4u + static_cast<std::size_t>(channel)]);
        check("zero-mirror surfaces produce neutral reflection radiance",
              matteReflectionOK && matteReflection.opticalContributionTarget &&
              reflectionEnergy < 0.0001);
        scene.meshes.front().materialOverride->roughness = reflectiveRoughness;
        meshCache.BeginFrame();
        const bool restoredGeometry = rasterizer.RenderGeometry(scene, quality, meshCache,
            gbuffer, ContextGeneration(), &diagnostic);
        meshCache.ReleaseUnused();

        FRayEffectOutputs all;
        const bool allOK = restoredGeometry && execute(true, true, true, all);
        const GLenum rayRestoreError = glGetError();
        const auto combined = captureLighting(all);
        check("all effects share one backend draw", allOK && rayRestoreError == GL_NO_ERROR &&
              all.shadowMaskTarget && all.globalIlluminationTarget &&
              all.opticalContributionTarget && rays.OwnedOutputTextureCount() == 3u);
        check("all effect targets contribute to SceneColorHDR", combined.first);

        // The optional Compute path consumes the exact same immutable
        // hardware-primary inputs and packed scene. Float16 outputs can differ
        // slightly through instruction ordering, so compare with a bounded
        // absolute+relative tolerance instead of vendor-golden pixels.
        if (!GraphicsCapabilities().SupportsComputeBackend())
        {
            std::printf("[SKIP] GL33-vs-GL43 ray comparison requires OpenGL 4.3 Compute/SSBO\n");
        }
        else
        {
            FOpenGLRayTracingBackendFactory productionFactory;
            std::unique_ptr<IRayTracingBackend> factoryGL33 =
                productionFactory.Create(ERayBackendKind::OpenGLCompatible,
                                         &diagnostic);
            std::unique_ptr<IRayTracingBackend> factoryGL43 =
                productionFactory.Create(ERayBackendKind::OpenGLCompute,
                                         &diagnostic);
            check("production factory returns distinct GL33 and GL43 implementations",
                  dynamic_cast<UGL33RayTracingBackend*>(factoryGL33.get()) &&
                  dynamic_cast<UGL43RayTracingBackend*>(factoryGL43.get()));

            UGL43RayTracingBackend computeRays;
            check("compute ray backend is lazy before requested work",
                  computeRays.Stats().resourceAllocations == 0u &&
                  computeRays.Stats().rayDispatches == 0u);
            FRayEffectInputs lazyInputs;
            lazyInputs.features.rayTracing = false;
            FRayEffectOutputs lazyOutputs;
            check("compute master-off path performs zero work without valid GL inputs",
                  computeRays.RenderEffects(lazyInputs, lazyOutputs, &diagnostic) &&
                  computeRays.Stats().resourceAllocations == 0u &&
                  computeRays.Stats().rayDispatches == 0u);

            auto executeCompute = [&](bool shadowsEnabled, bool giEnabled,
                                      bool reflectionsEnabled,
                                      FRayEffectOutputs& outputs)
            {
                FRayEffectInputs inputs;
                inputs.gbuffer = &gbuffer;
                inputs.scene = &scene;
                inputs.features.rayTracing = true;
                inputs.features.rayTracedShadows = shadowsEnabled;
                inputs.features.rayTracedGI = giEnabled;
                inputs.features.rayTracedReflections = reflectionsEnabled;
                inputs.features.rayTracedTranslucency = false;
                inputs.quality = quality;
                inputs.environmentTexture = lighting.EnvironmentTexture();
                inputs.width = inputs.height = 64;
                inputs.contextGeneration = ContextGeneration();
                return computeRays.RenderEffects(inputs, outputs, &diagnostic);
            };
            FRayEffectOutputs parityGL33Shadow, parityGL33GI,
                parityGL33Reflection, parityGL33All;
            const bool parityGL33ShadowOK = execute(
                true, false, false, parityGL33Shadow);
            const std::vector<float> gl33Shadow = readTarget(
                parityGL33Shadow.shadowMaskTarget, GL_RGBA, 4);
            const bool parityGL33GIOK = execute(
                false, true, false, parityGL33GI);
            const std::vector<float> gl33GI = readTarget(
                parityGL33GI.globalIlluminationTarget, GL_RGBA, 4);
            const bool parityGL33ReflectionOK = execute(
                false, false, true, parityGL33Reflection);
            const std::vector<float> gl33Reflection = readTarget(
                parityGL33Reflection.opticalContributionTarget, GL_RGBA, 4);
            const bool parityGL33AllOK = execute(
                true, true, true, parityGL33All);
            const std::vector<float> gl33AllShadow = readTarget(
                parityGL33All.shadowMaskTarget, GL_RGBA, 4);
            const std::vector<float> gl33AllGI = readTarget(
                parityGL33All.globalIlluminationTarget, GL_RGBA, 4);
            const std::vector<float> gl33AllReflection = readTarget(
                parityGL33All.opticalContributionTarget, GL_RGBA, 4);

            FRayEffectOutputs computeShadow, computeGI, computeReflection,
                computeAll;
            const bool computeShadowOK = executeCompute(
                true, false, false, computeShadow);
            const std::vector<float> gl43Shadow = readComputeTarget(
                computeShadow.shadowMaskTarget, GL_RGBA, 4);
            const bool computeGIOK = executeCompute(
                false, true, false, computeGI);
            const std::vector<float> gl43GI = readComputeTarget(
                computeGI.globalIlluminationTarget, GL_RGBA, 4);
            const bool computeReflectionOK = executeCompute(
                false, false, true, computeReflection);
            const std::vector<float> gl43Reflection = readComputeTarget(
                computeReflection.opticalContributionTarget, GL_RGBA, 4);
            const bool computeAllOK = executeCompute(
                true, true, true, computeAll);
            // Exercise the production texture-fetch barrier before any
            // test-only CPU texture-transfer barrier is issued.
            const auto computeLighting = captureLighting(computeAll);
            const std::vector<float> gl43AllShadow = readComputeTarget(
                computeAll.shadowMaskTarget, GL_RGBA, 4);
            const std::vector<float> gl43AllGI = readComputeTarget(
                computeAll.globalIlluminationTarget, GL_RGBA, 4);
            const std::vector<float> gl43AllReflection = readComputeTarget(
                computeAll.opticalContributionTarget, GL_RGBA, 4);

            check("GL43 shadows-only mask and values match GL33 tolerance",
                  parityGL33ShadowOK && computeShadowOK &&
                  computeShadow.shadowMaskTarget &&
                  !computeShadow.globalIlluminationTarget &&
                  !computeShadow.opticalContributionTarget &&
                  nearImages(gl33Shadow, gl43Shadow));
            check("GL43 GI-only mask and values match GL33 tolerance",
                  parityGL33GIOK && computeGIOK && !computeGI.shadowMaskTarget &&
                  computeGI.globalIlluminationTarget &&
                  !computeGI.opticalContributionTarget && nearImages(gl33GI, gl43GI));
            check("GL43 reflections-only mask and values match GL33 tolerance",
                  parityGL33ReflectionOK && computeReflectionOK &&
                  !computeReflection.shadowMaskTarget &&
                  !computeReflection.globalIlluminationTarget &&
                  computeReflection.opticalContributionTarget &&
                  nearImages(gl33Reflection, gl43Reflection));
            check("GL43 all-effects outputs match GL33 tolerance",
                  parityGL33AllOK && computeAllOK &&
                  computeAll.shadowMaskTarget &&
                  computeAll.globalIlluminationTarget &&
                  computeAll.opticalContributionTarget &&
                  nearImages(gl33AllShadow, gl43AllShadow) &&
                  nearImages(gl33AllGI, gl43AllGI) &&
                  nearImages(gl33AllReflection, gl43AllReflection));
            check("GL43 dispatch publishes image writes before sampling",
                  computeRays.Stats().rayDispatches == 4u &&
                  computeRays.Stats().memoryBarriers == 4u &&
                  glGetError() == GL_NO_ERROR);
            bool lightingNear = computeLighting.second.size() == combined.second.size();
            for (std::size_t i = 0; lightingNear &&
                 i < computeLighting.second.size(); ++i)
                lightingNear = std::abs(int(computeLighting.second[i]) -
                                         int(combined.second[i])) <= 8;
            check("GL43 outputs are sampled by the compositor",
                  computeLighting.first && lightingNear &&
                  computeLighting.second != rasterOnlyA.second);
            computeRays.Shutdown();
        }
        check("primary G-buffer identity remains unchanged",
              gbuffer.TextureResource(EHardwareGBufferSemantic::Identity)->NativeHandle() != 0 &&
              gbuffer.DepthTexture()->NativeHandle() != 0 && gbuffer.IsComplete());
        std::vector<float> primaryCoverageAfter(primaryCoverageBefore.size());
        std::vector<float> primaryDepthAfter(primaryDepthBefore.size());
        std::vector<std::uint32_t> primaryIdentityAfter(primaryIdentityBefore.size());
        glBindTexture(GL_TEXTURE_2D,
            gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage)->NativeHandle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT,
            primaryCoverageAfter.data());
        glBindTexture(GL_TEXTURE_2D, gbuffer.DepthTexture()->NativeHandle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT,
            primaryDepthAfter.data());
        glBindTexture(GL_TEXTURE_2D,
            gbuffer.TextureResource(EHardwareGBufferSemantic::Identity)->NativeHandle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA_INTEGER, GL_UNSIGNED_INT,
            primaryIdentityAfter.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        check("ray effects preserve G-buffer coverage depth object and material identity",
              primaryCoverageAfter == primaryCoverageBefore &&
              primaryDepthAfter == primaryDepthBefore &&
              primaryIdentityAfter == primaryIdentityBefore);

        const int savedGISamples = quality.giSamples;
        quality.giSamples = 0;
        FRayEffectOutputs zeroGI;
        const std::uint64_t drawsBeforeZeroGI = rays.Stats().rayDraws;
        const bool zeroGIOK = execute(false, true, false, zeroGI);
        check("zero-sample GI is absent with no ray draw", zeroGIOK &&
              !zeroGI.globalIlluminationTarget &&
              rays.Stats().rayDraws == drawsBeforeZeroGI);
        quality.giSamples = savedGISamples;

        UGL43RayTracingBackend computeQualityRays;
        const bool computeQualityAvailable =
            GraphicsCapabilities().SupportsComputeBackend();
        auto executeComputeQuality = [&](bool shadowsEnabled, bool giEnabled,
                                         bool reflectionsEnabled,
                                         FRayEffectOutputs& outputs)
        {
            if (!computeQualityAvailable) return false;
            FRayEffectInputs inputs;
            inputs.gbuffer = &gbuffer;
            inputs.scene = &scene;
            inputs.features.rayTracing = true;
            inputs.features.rayTracedShadows = shadowsEnabled;
            inputs.features.rayTracedGI = giEnabled;
            inputs.features.rayTracedReflections = reflectionsEnabled;
            inputs.quality = quality;
            inputs.environmentTexture = lighting.EnvironmentTexture();
            inputs.width = inputs.height = 64;
            inputs.contextGeneration = ContextGeneration();
            return computeQualityRays.RenderEffects(inputs, outputs, &diagnostic);
        };
        std::vector<double> bounceEnergy;
        bool computeBounceParity = true;
        quality.giSamples = 4;
        for (int bounces = 0; bounces <= 4; ++bounces)
        {
            quality.giBounces = bounces;
            FRayEffectOutputs bounced;
            std::vector<float> pixels(64u * 64u * 4u, 0.0f);
            if (execute(false, true, false, bounced) &&
                bounced.globalIlluminationTarget)
            {
                glBindTexture(GL_TEXTURE_2D, static_cast<unsigned>(
                    bounced.globalIlluminationTarget->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            if (computeQualityAvailable)
            {
                FRayEffectOutputs computeBounced;
                const bool computeBouncedOK = executeComputeQuality(
                    false, true, false, computeBounced);
                const std::vector<float> computePixels = readComputeTarget(
                    computeBounced.globalIlluminationTarget, GL_RGBA, 4);
                computeBounceParity = computeBounceParity && computeBouncedOK &&
                    computeBounced.globalIlluminationTarget &&
                    nearImages(pixels, computePixels);
            }
            double rgb = 0.0;
            for (std::size_t pixel = 0; pixel < pixels.size() / 4u; ++pixel)
                rgb += std::fabs(pixels[pixel * 4u]) +
                    std::fabs(pixels[pixel * 4u + 1]) +
                    std::fabs(pixels[pixel * 4u + 2]);
            bounceEnergy.push_back(rgb);
        }
        int differentBouncePairs = 0;
        for (std::size_t i = 1; i < bounceEnergy.size(); ++i)
            if (std::fabs(bounceEnergy[i] - bounceEnergy[i - 1]) > 0.001)
                ++differentBouncePairs;
        check("GI bounce counts 0 through 4 have observable iterative semantics",
              differentBouncePairs >= 2);
        if (computeQualityAvailable)
            check("GL43 GI bounce counts 0 through 4 match GL33 semantics",
                  computeBounceParity);

        auto readGIConfiguration = [&](int samples, int bounces)
        {
            quality.giSamples = samples;
            quality.giBounces = bounces;
            FRayEffectOutputs output;
            std::vector<float> pixels(64u * 64u * 4u, 0.0f);
            if (execute(false, true, false, output) &&
                output.globalIlluminationTarget)
            {
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
                    output.globalIlluminationTarget->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            return pixels;
        };
        const std::vector<float> giEightByFour = readGIConfiguration(8, 4);
        const std::vector<float> giThirtyTwoByFour = readGIConfiguration(32, 4);
        const std::vector<float> giThirtyTwoByTwo = readGIConfiguration(32, 2);
        std::vector<float> computeThirtyTwoByFour;
        bool computeMaximumGI = true;
        if (computeQualityAvailable)
        {
            quality.giSamples = 32;
            quality.giBounces = 4;
            FRayEffectOutputs computeMaximum;
            computeMaximumGI = executeComputeQuality(
                false, true, false, computeMaximum);
            computeThirtyTwoByFour = readComputeTarget(
                computeMaximum.globalIlluminationTarget, GL_RGBA, 4);
        }
        double maximumSampleDifference = 0.0;
        double maximumBounceDifference = 0.0;
        for (std::size_t pixel = 0; pixel < giEightByFour.size() / 4u; ++pixel)
            for (int channel = 0; channel < 3; ++channel)
            {
                const std::size_t index = pixel * 4u +
                    static_cast<std::size_t>(channel);
                maximumSampleDifference += std::fabs(
                    giEightByFour[index] - giThirtyTwoByFour[index]);
                maximumBounceDifference += std::fabs(
                    giThirtyTwoByTwo[index] - giThirtyTwoByFour[index]);
            }
        check("GI consumes the maximum 32-sample configuration",
              maximumSampleDifference > 0.01);
        check("GI consumes the maximum four-bounce configuration",
              maximumBounceDifference > 0.01);
        if (computeQualityAvailable)
            check("GL43 maximum 32-sample four-bounce GI matches GL33",
                  computeMaximumGI &&
                  nearImages(giThirtyTwoByFour, computeThirtyTwoByFour));

        Material secondaryPlain;
        secondaryPlain.baseColor = glm::vec3(0.9f, 0.05f, 0.05f);

        Material secondaryTextured;
        secondaryTextured.baseColor = glm::vec3(1.0f);

        secondaryTextured.texWidth = secondaryTextured.texHeight = 2;
        secondaryTextured.texChannels = 3;
        secondaryTextured.diffuseTexPath = "memory://secondary-hit-blue";
        secondaryTextured.texData = {
            0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255,
        };
        plane->materials = {secondaryPlain, secondaryTextured};
        plane->triMaterial = {0u, 1u};
        const auto savedPlaneOverride = scene.meshes[1].materialOverride;
        scene.meshes[1].materialOverride.reset();
        scene.meshes[1].materialSlots = {
            resolved(secondaryPlain), resolved(secondaryTextured)};
        scene.meshes[1].materialSlotIdentities = {810u, 811u};
        scene.meshes[1].triangleMaterialSlots = &plane->triMaterial;
        scene.meshes[1].triangleMaterialSlotCount = plane->triMaterial.size();
        plane->MarkGeometryDirty();
        quality.giSamples = 16;
        quality.giBounces = 1;
        auto readSecondaryGI = [&]()
        {
            FRayEffectOutputs output;
            std::vector<float> pixels(64u * 64u * 4u, 0.0f);
            if (execute(false, true, false, output) &&
                output.globalIlluminationTarget)
            {
                glBindTexture(GL_TEXTURE_2D, static_cast<unsigned>(
                    output.globalIlluminationTarget->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            return pixels;
        };
        const std::vector<float> blueSecondary = readSecondaryGI();
        std::vector<float> computeBlueSecondary;
        if (computeQualityAvailable)
        {
            FRayEffectOutputs output;
            const bool okay = executeComputeQuality(false, true, false, output);
            computeBlueSecondary = readComputeTarget(
                output.globalIlluminationTarget, GL_RGBA, 4);
            if (!okay) computeBlueSecondary.clear();
        }
        const std::uint64_t secondaryBLASBefore = rays.Stats().blasUploads;
        const std::uint64_t secondaryMaterialsBefore = rays.Stats().materialUploads;
        std::fill(secondaryTextured.texData.begin(), secondaryTextured.texData.end(), 0u);
        for (std::size_t byte = 0; byte < secondaryTextured.texData.size(); byte += 3u)
            secondaryTextured.texData[byte] = 255u;
        secondaryTextured.MarkRuntimeDirty();
        const std::vector<float> redSecondary = readSecondaryGI();
        std::vector<float> computeRedSecondary;
        if (computeQualityAvailable)
        {
            FRayEffectOutputs output;
            const bool okay = executeComputeQuality(false, true, false, output);
            computeRedSecondary = readComputeTarget(
                output.globalIlluminationTarget, GL_RGBA, 4);
            if (!okay) computeRedSecondary.clear();
        }
        double secondaryDifference = 0.0;
        for (std::size_t pixel = 0; pixel < blueSecondary.size() / 4u; ++pixel)
            for (int channel = 0; channel < 3; ++channel)
                secondaryDifference += std::fabs(blueSecondary[pixel * 4u + channel] -
                    redSecondary[pixel * 4u + channel]);
        check("multi-slot textured secondary hits use actual UV material and revision",
              secondaryDifference > 0.01 &&
              rays.Stats().blasUploads == secondaryBLASBefore &&
              rays.Stats().materialUploads == secondaryMaterialsBefore + 1u);
        if (computeQualityAvailable)
        {
            double computeSecondaryDifference = 0.0;
            for (std::size_t pixel = 0;
                 pixel < computeBlueSecondary.size() / 4u; ++pixel)
                for (int channel = 0; channel < 3; ++channel)
                    computeSecondaryDifference += std::fabs(
                        computeBlueSecondary[pixel * 4u + channel] -
                        computeRedSecondary[pixel * 4u + channel]);
            check("GL43 multi-slot textured secondary hit follows the same revision",
                  computeSecondaryDifference > 0.01 &&
                  computeQualityRays.Stats().materialUploads >= 2u);
        }
        scene.meshes[1].materialOverride = savedPlaneOverride;
        scene.meshes[1].materialSlots.clear();
        scene.meshes[1].materialSlotIdentities.clear();
        scene.meshes[1].triangleMaterialSlots = nullptr;
        scene.meshes[1].triangleMaterialSlotCount = 0;

        const auto savedLights = scene.pointLights;
        for (int light = 1; light < 16; ++light)
            scene.pointLights.push_back({
                glm::vec3(float((light % 4) - 2), 2.0f + float(light % 3),
                          -3.0f - float(light / 4)),
                light >= 8 ? glm::vec3(4.0f, 2.0f, 1.0f) : glm::vec3(0.1f)});
        quality.giSamples = 32;
        quality.giBounces = 4;
        quality.shadowSamples = 16;
        FRayEffectOutputs maximumQuality;
        const bool maximumQualityOK = execute(true, true, false, maximumQuality);
        FRayEffectOutputs computeMaximumQuality;
        const bool computeMaximumQualityOK = computeQualityAvailable &&
            executeComputeQuality(true, true, false, computeMaximumQuality);
        check("GL33 honors GI 32x4 shadows 16 and point lights 9 through 16",
              maximumQualityOK && maximumQuality.shadowMaskTarget &&
              maximumQuality.globalIlluminationTarget && glGetError() == GL_NO_ERROR);
        if (computeQualityAvailable)
            check("GL43 honors maximum quality and all 16 lights with GL33 parity",
                  computeMaximumQualityOK &&
                  nearImages(readTarget(maximumQuality.shadowMaskTarget,
                                        GL_RGBA, 4),
                              readComputeTarget(computeMaximumQuality.shadowMaskTarget,
                                        GL_RGBA, 4)) &&
                  nearImages(readTarget(maximumQuality.globalIlluminationTarget,
                                        GL_RGBA, 4),
                              readComputeTarget(computeMaximumQuality.globalIlluminationTarget,
                                        GL_RGBA, 4)));
        scene.pointLights = savedLights;
        quality.giSamples = savedGISamples;
        quality.giBounces = 2;
        quality.shadowSamples = 2;
        computeQualityRays.Shutdown();

        // One hardware-primary pixel reflects into a known secondary triangle.
        // The literal expected value follows full-layer resampling followed by
        // hardware sRGB decode/filtering and one application of base color and AO.
        UHardwareGBuffer controlledGBuffer;
        const bool controlledGBufferOK = controlledGBuffer.Resize(
            1, 1, ContextGeneration());
        if (controlledGBufferOK && controlledGBuffer.BindForGeometry())
        {
            const GLfloat positionCoverage[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const GLfloat geometricNormal[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat shadingNormal[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat primaryAlbedo[4] = {1.0f, 1.0f, 1.0f, 8.0f};
            const GLfloat primarySpecular[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const GLuint primaryIdentity[4] = {71u, 72u, 0u, 0u};
            const GLfloat black[4] = {};
            const GLfloat depth = 0.5f;
            glClearBufferfv(GL_COLOR, 0, positionCoverage);
            glClearBufferfv(GL_COLOR, 1, geometricNormal);
            glClearBufferfv(GL_COLOR, 2, shadingNormal);
            glClearBufferfv(GL_COLOR, 3, primaryAlbedo);
            glClearBufferfv(GL_COLOR, 4, primarySpecular);
            glClearBufferuiv(GL_COLOR, 5, primaryIdentity);
            glClearBufferfv(GL_COLOR, 6, black);
            glClearBufferfv(GL_COLOR, 7, black);
            glClearBufferfv(GL_DEPTH, 0, &depth);
            controlledGBuffer.EndGeometry();
        }
        UMesh controlledSurface;
        controlledSurface.vertices = {
            {glm::vec3(-2.0f, -2.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f),
             glm::vec2(0.0f, 0.0f)},
            {glm::vec3( 2.0f, -2.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f),
             glm::vec2(0.8f, 0.4f)},
            {glm::vec3( 0.0f,  2.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f),
             glm::vec2(0.4f, 1.0f)},
        };
        controlledSurface.indices = {0u, 1u, 2u};
        controlledSurface.FinalizeGeometry();
        Material controlledMaterial;
        controlledMaterial.baseColor = glm::vec3(0.5f, 0.25f, 0.75f);
        controlledMaterial.ao = 0.55f;

        controlledMaterial.texWidth = 3;
        controlledMaterial.texHeight = 2;
        controlledMaterial.texChannels = 3;
        controlledMaterial.wrapMode = EWrapMode::Clamp;
        controlledMaterial.diffuseTexPath = "memory://linear-parity-3x2";
        controlledMaterial.texData = {
              0,   0,   0, 100,  40,  20, 240,  80,  40,
             20, 120,  60, 140, 200, 100, 255, 240, 180,
        };
        FRenderMeshInstance controlledInstance;
        controlledInstance.mesh = &controlledSurface;
        controlledInstance.materialOverride = resolved(controlledMaterial);
        controlledInstance.materialOverrideIdentity = 902u;
        controlledInstance.objectIdentity = 901u;
        Material largerAtlasMaterial;
        largerAtlasMaterial.baseColor = glm::vec3(1.0f);
        largerAtlasMaterial.texWidth = 7;
        largerAtlasMaterial.texHeight = 5;
        largerAtlasMaterial.texChannels = 3;
        largerAtlasMaterial.diffuseTexPath = "memory://larger-atlas-neighbor";
        largerAtlasMaterial.texData.assign(7u * 5u * 3u, 255u);
        FRenderMeshInstance largerAtlasInstance = controlledInstance;
        largerAtlasInstance.modelTransform = glm::translate(glm::mat4(1.0f),
            glm::vec3(100.0f, 0.0f, 0.0f));
        largerAtlasInstance.materialOverride = resolved(largerAtlasMaterial);
        largerAtlasInstance.materialOverrideIdentity = 904u;
        largerAtlasInstance.objectIdentity = 903u;
        FRenderScene controlledScene;
        controlledScene.camera.eye = glm::vec3(0.0f, 0.0f, 1.0f);
        controlledScene.environment.tint = glm::vec3(0.0f);
        controlledScene.environment.horizon = glm::vec3(0.0f);
        controlledScene.environment.zenith = glm::vec3(0.0f);
        controlledScene.meshes.push_back(controlledInstance);
        controlledScene.meshes.push_back(largerAtlasInstance);
        FRenderQuality controlledQuality;
        controlledQuality.reflStrength = 1.0f;
        UGL33RayTracingBackend controlledRays;
        FRayEffectInputs controlledInputs;
        controlledInputs.gbuffer = &controlledGBuffer;
        controlledInputs.scene = &controlledScene;
        controlledInputs.features.rayTracing = true;
        controlledInputs.features.rayTracedReflections = true;
        controlledInputs.features.rayTracedTranslucency = false;
        controlledInputs.quality = controlledQuality;
        controlledInputs.width = controlledInputs.height = 1;
        controlledInputs.contextGeneration = ContextGeneration();

        // The centered triangle blocks only the red light. The green light is
        // far enough to the side that its segment misses the triangle. An
        // averaged scalar visibility would leave both channels non-zero;
        // the RGB mask blocks red, preserves green and leaves zero-energy blue neutral.
        controlledScene.pointLights = {
            {glm::vec3(0.0f, 0.0f, 4.0f), glm::vec3(16.0f, 0.0f, 0.0f)},
            {glm::vec3(8.0f, 0.0f, 4.0f), glm::vec3(0.0f, 180.0f, 0.0f)},
        };
        controlledInputs.features.rayTracedReflections = false;
        controlledInputs.features.rayTracedShadows = true;
        controlledInputs.quality.shadowSamples = 4;
        controlledInputs.quality.shadowSoftness = 0.0f;
        FRayEffectOutputs coloredShadow;
        glm::vec4 coloredShadowPixel(0.0f);
        const bool coloredShadowOK = controlledGBufferOK &&
            controlledRays.RenderEffects(controlledInputs, coloredShadow,
                &diagnostic);
        if (coloredShadowOK && coloredShadow.shadowMaskTarget)
        {
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
                coloredShadow.shadowMaskTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT,
                &coloredShadowPixel[0]);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        check("per-light colored shadow removes only the blocked light",
              coloredShadowOK && coloredShadow.shadowMaskTarget &&
              coloredShadowPixel.r < 0.01f && coloredShadowPixel.g > 0.99f &&
              coloredShadowPixel.b > 0.99f &&
              std::fabs(coloredShadowPixel.a - 1.0f) < 0.001f);
        std::printf("visual-probe per-light-shadow rgba=(%.6f,%.6f,%.6f,%.6f)\n",
            coloredShadowPixel.r, coloredShadowPixel.g, coloredShadowPixel.b,
            coloredShadowPixel.a);

        // Both lights contribute red. A raster mask attenuates only the first,
        // while an RGB ray mask attenuates the sum, including the second light.
        {
            FRenderScene lights;
            lights.camera.eye=glm::vec3(0,0,1);
            lights.pointLights={{glm::vec3(0,0,1),glm::vec3(1,0,0)},
                                {glm::vec3(0,0,1),glm::vec3(1,1,1)}};
            URasterLightingPass pass;
            const bool ready=pass.Init(ContextGeneration(),lightingDevice,&diagnostic);
            auto checkMask=[&](ERHIPixelFormat format, const void* data, int lightIndex, glm::vec3 expected) {
                FRHITextureDesc desc; desc.width=desc.height=1; desc.format=format; desc.initialData=data;
                auto mask=lightingDevice.CreateTexture(desc);
                auto commands=lightingDevice.CreateCommandList();
                FShadowParameters shadowParams; shadowParams.uShadowLightIndex=lightIndex;
                auto hdr = TestHDRTarget(lightingDevice, 1, 1);
                if (!ready || !mask || !commands || !hdr ||
                    !pass.Render(lights, controlledQuality, controlledGBuffer, *hdr, lightingDevice,
                        *commands, ERasterLightingStage::Indirect, &diagnostic) ||
                    !pass.Render(lights, controlledQuality, controlledGBuffer, *hdr, lightingDevice,
                        *commands, ERasterLightingStage::Direct, &diagnostic, &shadowParams, mask.get()))
                    return false;
                commands.reset();
                const auto pixel = TestReadHDRPixel(*hdr, 0, 0);
                return glm::length(glm::vec3(pixel)-expected)<0.002f;
            };
            const unsigned char rasterMask=51;
            const float rayMask[]={0.25f,0.5f,0.75f,1.0f};
            check("raster mask only attenuates the indexed point light",
                  checkMask(ERHIPixelFormat::R8,&rasterMask,0,glm::vec3(1.2f,1,1)));
            check("ray mask attenuates summed direct light per channel",
                  checkMask(ERHIPixelFormat::RGBA16F,rayMask,-1,glm::vec3(0.5f,0.5f,0.75f)));
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        controlledScene.pointLights.clear();
        const FRenderEnvironment savedControlledSky = controlledScene.environment;
        controlledScene.environment.tint = glm::vec3(0.75f, 0.8f, 0.9f);
        controlledScene.environment.horizon = controlledScene.environment.zenith = glm::vec3(0.6f, 0.7f, 0.8f);
        controlledInputs.quality.ambientStrength = 1.6f;
        controlledInputs.features.rayTracedShadows = false;
        controlledInputs.features.rayTracedReflections = true;
        FRayEffectOutputs controlledReflection;
        glm::vec4 controlledPixel(0.0f);
        const bool controlledReflectionOK = controlledGBufferOK &&
            controlledRays.RenderEffects(controlledInputs, controlledReflection,
                &diagnostic);
        if (controlledReflectionOK && controlledReflection.opticalContributionTarget)
        {
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
                controlledReflection.opticalContributionTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT,
                &controlledPixel[0]);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        const glm::vec3 sampledDiffuse(0.030380249f, 0.039031982f, 0.026977539f);
        const glm::vec3 expectedSecondary = sampledDiffuse * controlledMaterial.ao *
            controlledScene.environment.horizon * controlledScene.environment.tint * (0.5f * controlledInputs.quality.ambientStrength);
        const glm::vec3 controlledError = glm::abs(
            glm::vec3(controlledPixel) - expectedSecondary);
        check("secondary ambient applies textured diffuse, AO and raster sky weighting once",
              controlledReflectionOK && controlledReflection.opticalContributionTarget &&
              glm::all(glm::lessThan(controlledError, glm::vec3(0.0004f))));
        check("full mirror optical alpha removes local diffuse contribution",
              controlledReflectionOK && std::fabs(controlledPixel.a) < 0.001f);
        std::printf("visual-probe full-mirror optical=(%.6f,%.6f,%.6f) localWeight=%.6f\n",
            controlledPixel.r, controlledPixel.g, controlledPixel.b,
            controlledPixel.a);

        UGL43RayTracingBackend computeControlledRays;
        glm::vec4 computeControlledPixel(0.0f);
        FRayEffectOutputs computeControlledReflection;
        const bool computeControlledReflectionOK = computeQualityAvailable &&
            controlledGBufferOK && computeControlledRays.RenderEffects(
                controlledInputs, computeControlledReflection, &diagnostic);
        if (computeControlledReflectionOK &&
            computeControlledReflection.opticalContributionTarget)
        {
            glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
                computeControlledReflection.opticalContributionTarget->identity));
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT,
                &computeControlledPixel[0]);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        auto verifyRayAtlasSampling = [&](const char* label, GLuint atlas)
        {
            glBindTexture(GL_TEXTURE_2D_ARRAY, atlas);
            GLint internal = 0, minFilter = 0;
            GLint finalWidth = 0, finalHeight = 0, beyondWidth = -1;
            glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 0,
                GL_TEXTURE_INTERNAL_FORMAT, &internal);
            glGetTexParameteriv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER,
                &minFilter);
            glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 2,
                GL_TEXTURE_WIDTH, &finalWidth);
            glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 2,
                GL_TEXTURE_HEIGHT, &finalHeight);
            glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, 3,
                GL_TEXTURE_WIDTH, &beyondWidth);
            GLfloat anisotropy = 1.0f, maximum = 1.0f;
            if (GLEW_EXT_texture_filter_anisotropic)
            {
                glGetTexParameterfv(GL_TEXTURE_2D_ARRAY,
                    GL_TEXTURE_MAX_ANISOTROPY_EXT, &anisotropy);
                glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
            }
            glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
            check(label, atlas != 0 && internal == GL_SRGB8_ALPHA8 &&
                  minFilter == GL_LINEAR_MIPMAP_LINEAR && finalWidth == 1 &&
                  finalHeight == 1 && beyondWidth == 0 &&
                  anisotropy >= 1.0f && anisotropy <= maximum);
        };
        verifyRayAtlasSampling(
            "GL33 ray material array is sRGB with complete bounded filtering",
            static_cast<GLuint>(controlledRays.MaterialAtlasTextureForTesting()));
        if (computeQualityAvailable)
            verifyRayAtlasSampling(
                "GL43 ray material array is sRGB with complete bounded filtering",
                static_cast<GLuint>(
                    computeControlledRays.MaterialAtlasTextureForTesting()));
        const auto gl33StatsBeforeAnisotropy = controlledRays.Stats();
        const auto gl43StatsBeforeAnisotropy = computeControlledRays.Stats();
        const GLuint gl33AtlasBeforeAnisotropy = static_cast<GLuint>(
            controlledRays.MaterialAtlasTextureForTesting());
        const GLuint gl43AtlasBeforeAnisotropy = static_cast<GLuint>(
            computeControlledRays.MaterialAtlasTextureForTesting());
        controlledInputs.quality.anisotropy = 1.0f;
        FRayEffectOutputs oneXGL33Outputs, oneXGL43Outputs;
        const bool oneXGL33OK = controlledRays.RenderEffects(
            controlledInputs, oneXGL33Outputs, &diagnostic);
        const bool oneXGL43OK = !computeQualityAvailable ||
            computeControlledRays.RenderEffects(
                controlledInputs, oneXGL43Outputs, &diagnostic);
        auto residentAtlasAnisotropy = [](GLuint atlas)
        {
            GLfloat value = 1.0f;
            if (GLEW_EXT_texture_filter_anisotropic && atlas)
            {
                glBindTexture(GL_TEXTURE_2D_ARRAY, atlas);
                glGetTexParameterfv(GL_TEXTURE_2D_ARRAY,
                    GL_TEXTURE_MAX_ANISOTROPY_EXT, &value);
                glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
            }
            return value;
        };
        const auto gl33StatsAfterAnisotropy = controlledRays.Stats();
        const auto gl43StatsAfterAnisotropy = computeControlledRays.Stats();
        check("GL33 quality-only anisotropy updates without atlas repack",
              oneXGL33OK && controlledRays.MaterialAtlasTextureForTesting() ==
                  gl33AtlasBeforeAnisotropy &&
              std::fabs(residentAtlasAnisotropy(gl33AtlasBeforeAnisotropy) -
                        1.0f) < 0.001f &&
              gl33StatsAfterAnisotropy.resourceAllocations ==
                  gl33StatsBeforeAnisotropy.resourceAllocations &&
              gl33StatsAfterAnisotropy.sceneUploadAttempts ==
                  gl33StatsBeforeAnisotropy.sceneUploadAttempts &&
              gl33StatsAfterAnisotropy.materialUploads ==
                  gl33StatsBeforeAnisotropy.materialUploads &&
              gl33StatsAfterAnisotropy.textureUploadCalls ==
                  gl33StatsBeforeAnisotropy.textureUploadCalls);
        if (computeQualityAvailable)
            check("GL43 quality-only anisotropy updates without atlas repack",
                  oneXGL43OK &&
                  computeControlledRays.MaterialAtlasTextureForTesting() ==
                      gl43AtlasBeforeAnisotropy &&
                  std::fabs(residentAtlasAnisotropy(gl43AtlasBeforeAnisotropy) -
                            1.0f) < 0.001f &&
                  gl43StatsAfterAnisotropy.resourceAllocations ==
                      gl43StatsBeforeAnisotropy.resourceAllocations &&
                  gl43StatsAfterAnisotropy.sceneUploadAttempts ==
                      gl43StatsBeforeAnisotropy.sceneUploadAttempts &&
                  gl43StatsAfterAnisotropy.materialUploads ==
                      gl43StatsBeforeAnisotropy.materialUploads &&
                  gl43StatsAfterAnisotropy.textureUploadCalls ==
                      gl43StatsBeforeAnisotropy.textureUploadCalls);
        if (computeQualityAvailable)
            check("GL43 non-white mixed-resolution textured secondary hit matches GL33",
                  computeControlledReflectionOK &&
                  glm::all(glm::lessThan(glm::abs(
                      glm::vec3(computeControlledPixel - controlledPixel)),
                      glm::vec3(0.003f))));

        GLuint controlledHDRITexture = 0;
        const float controlledHDRIPixels[12] = {
            0.2f, 1.4f, 0.4f, 0.2f, 1.4f, 0.4f,
            0.2f, 1.4f, 0.4f, 0.2f, 1.4f, 0.4f,
        };
        glGenTextures(1, &controlledHDRITexture);
        glBindTexture(GL_TEXTURE_2D, controlledHDRITexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, 2, 2, 0, GL_RGB,
            GL_FLOAT, controlledHDRIPixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        controlledInputs.environmentTexture = controlledHDRITexture;
        FRayEffectOutputs controlledHDRIGL33, controlledHDRIGL43;
        const bool controlledHDRIGL33OK = controlledRays.RenderEffects(
            controlledInputs, controlledHDRIGL33, &diagnostic);
        const bool controlledHDRIGL43OK = computeQualityAvailable &&
            computeControlledRays.RenderEffects(controlledInputs,
                controlledHDRIGL43, &diagnostic);
        if (computeQualityAvailable)
            check("GL43 HDRI reflection and secondary shading match GL33",
                  controlledHDRIGL33OK && controlledHDRIGL43OK &&
                  nearImages(readTarget(controlledHDRIGL33.opticalContributionTarget,
                                        GL_RGBA, 4, 1, 1),
                              readComputeTarget(controlledHDRIGL43.opticalContributionTarget,
                                        GL_RGBA, 4, 1, 1)));
        controlledInputs.environmentTexture = 0;
        glDeleteTextures(1, &controlledHDRITexture);
        controlledScene.environment = savedControlledSky;
        controlledInputs.quality.ambientStrength = controlledQuality.ambientStrength;

        auto renderControlledPixel = [&](IRayTracingBackend& backend,
                                         const FRayEffectInputs& inputs,
                                         bool optical)
        {
            FRayEffectOutputs output;
            glm::vec4 pixel(-1.0f);
            const bool okay = backend.RenderEffects(inputs, output, &diagnostic);
            const std::optional<FRenderOutputView>& target = optical
                ? output.opticalContributionTarget : output.shadowMaskTarget;
            if (okay && target)
            {
                glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
                glBindTexture(GL_TEXTURE_2D,
                    static_cast<GLuint>(target->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, &pixel[0]);
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            return std::make_pair(okay && target.has_value(), pixel);
        };

        // Translucency requests share the optical target allocation but must
        // not silently enable the independent legacy mirror control.
        controlledInputs.features.rayTracedReflections = false;
        controlledInputs.features.rayTracedTranslucency = true;
        const auto translucencyOnly33 = renderControlledPixel(
            controlledRays, controlledInputs, true);
        const auto translucencyOnly43 = computeQualityAvailable
            ? renderControlledPixel(computeControlledRays, controlledInputs, true)
            : std::make_pair(false, glm::vec4(0.0f));
        check("translucency-only keeps opaque mirror contribution zero on GL33",
              translucencyOnly33.first &&
              glm::length(glm::vec3(translucencyOnly33.second)) < 0.001f &&
              std::fabs(translucencyOnly33.second.a - 1.0f) < 0.001f);
        if (computeQualityAvailable)
            check("GL43 translucency-only mirror-zero result matches GL33",
                  translucencyOnly43.first &&
                  glm::length(glm::vec3(translucencyOnly43.second)) < 0.001f &&
                  std::fabs(translucencyOnly43.second.a - 1.0f) < 0.001f &&
                  glm::length(glm::vec4(translucencyOnly43.second -
                                        translucencyOnly33.second)) < 0.015f);

        // Two opposing sheets can provide a plausible exit even though the
        // mesh is open. Closed-volume validity must force reflected green sky
        // rather than allowing the red continuation marker to transmit.
        UMesh openSlab;
        openSlab.vertices = {
            {{-2.0f, -2.0f,  0.0f}, {0.0f, 0.0f,  1.0f}, {}},
            {{ 2.0f, -2.0f,  0.0f}, {0.0f, 0.0f,  1.0f}, {}},
            {{ 0.0f,  2.0f,  0.0f}, {0.0f, 0.0f,  1.0f}, {}},
            {{-2.0f, -2.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {}},
            {{ 0.0f,  2.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {}},
            {{ 2.0f, -2.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {}},
        };
        openSlab.indices = {0u, 1u, 2u, 3u, 4u, 5u};
        openSlab.FinalizeGeometry();
        UMesh redMarker;
        redMarker.vertices = {
            {{-3.0f, -3.0f, -2.0f}, {0.0f, 0.0f, 1.0f}, {}},
            {{ 3.0f, -3.0f, -2.0f}, {0.0f, 0.0f, 1.0f}, {}},
            {{ 0.0f,  3.0f, -2.0f}, {0.0f, 0.0f, 1.0f}, {}},
        };
        redMarker.indices = {0u, 1u, 2u};
        redMarker.FinalizeGeometry();
        Material glassMaterial;
        glassMaterial.blendMode = EMaterialBlendMode::Translucent;
        glassMaterial.rayTracedGlass = true;
        glassMaterial.opacity = 0.0f;
        glassMaterial.refraction = 1.52f;
        glassMaterial.transmittanceColor = glm::vec3(0.25f, 0.5f, 1.0f);
        glassMaterial.transmittanceDistance = 1.0f;
        glassMaterial.castRayTracedShadows = true;
        Material markerMaterial;
        markerMaterial.emissive = glm::vec3(1.0f, 0.0f, 0.0f);
        FRenderMeshInstance openSlabInstance;
        openSlabInstance.mesh = &openSlab;
        openSlabInstance.materialOverride = resolved(glassMaterial);
        openSlabInstance.materialOverrideIdentity = 72u;
        openSlabInstance.objectIdentity = 71u;
        FRenderMeshInstance markerInstance;
        markerInstance.mesh = &redMarker;
        markerInstance.materialOverride = resolved(markerMaterial);
        markerInstance.materialOverrideIdentity = 73u;
        markerInstance.objectIdentity = 73u;
        FRenderScene openFallbackScene;
        openFallbackScene.camera.eye = glm::vec3(0.0f, 0.0f, 1.0f);
        openFallbackScene.environment.tint = glm::vec3(1.0f);
        openFallbackScene.environment.horizon = glm::vec3(0.0f, 1.0f, 0.0f);
        openFallbackScene.environment.zenith = glm::vec3(0.0f, 1.0f, 0.0f);
        openFallbackScene.meshes = {openSlabInstance, markerInstance};
        openFallbackScene.materialsByIdentity.resize(73u);
        openFallbackScene.materialsByIdentity[71] = *openSlabInstance.materialOverride;
        openFallbackScene.materialsByIdentity[72] = *markerInstance.materialOverride;
        FRayEffectInputs openFallbackInputs = controlledInputs;
        openFallbackInputs.scene = &openFallbackScene;
        const auto openFallback33 = renderControlledPixel(
            controlledRays, openFallbackInputs, true);
        const auto openFallback43 = computeQualityAvailable
            ? renderControlledPixel(computeControlledRays, openFallbackInputs, true)
            : std::make_pair(false, glm::vec4(0.0f));
        check("open transmissive mesh renders reflection fallback on GL33",
              openFallback33.first && openFallback33.second.g > 0.9f &&
              openFallback33.second.r < 0.05f);
        std::printf("visual-probe open-glass-reflection-fallback rgb=(%.6f,%.6f,%.6f)\n",
            openFallback33.second.r, openFallback33.second.g,
            openFallback33.second.b);
        if (computeQualityAvailable)
            check("GL43 open-volume reflection fallback matches GL33",
                  openFallback43.first && openFallback43.second.g > 0.9f &&
                  openFallback43.second.r < 0.05f &&
                  glm::length(glm::vec3(openFallback43.second -
                                        openFallback33.second)) < 0.015f);

        // A grazing camera ray enters the cube's front face, hits the top face
        // above the glass-to-air critical angle, reflects internally, then
        // exits through the back. The procedural sky is red above and blue
        // below, so returning the unrelated entry reflection is unmistakably
        // red while the bounded internal continuation is predominantly blue.
        std::unique_ptr<UMesh> tirVolume(UMesh::GenerateCube(glm::vec3(0.5f)));
        Material tirGlass;
        tirGlass.blendMode = EMaterialBlendMode::Translucent;
        tirGlass.rayTracedGlass = true;
        tirGlass.opacity = 0.0f;
        tirGlass.refraction = 1.52f;
        FRenderMeshInstance tirInstance;
        tirInstance.mesh = tirVolume.get();
        tirInstance.materialOverride = resolved(tirGlass);
        tirInstance.materialOverrideIdentity = 1u;
        tirInstance.objectIdentity = 1u;
        FRenderScene tirScene;
        tirScene.camera.eye = glm::vec3(0.0f, -0.912f, 0.91f);
        tirScene.environment.tint = glm::vec3(1.0f);
        tirScene.environment.horizon = glm::vec3(0.0f, 0.0f, 1.0f);
        tirScene.environment.zenith = glm::vec3(1.0f, 0.0f, 0.0f);
        tirScene.meshes = {tirInstance};
        tirScene.materialsByIdentity = {*tirInstance.materialOverride};
        if (controlledGBuffer.BindForGeometry())
        {
            const GLfloat tirPosition[4] = {0.0f, 0.0f, 0.5f, 1.0f};
            const GLfloat tirNormal[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat tirModel[4] = {0.0f, 0.0f, 1.0f, 2.0f};
            const GLuint tirIdentity[4] = {1u, 1u, 0u, 0u};
            glClearBufferfv(GL_COLOR, 0, tirPosition);
            glClearBufferfv(GL_COLOR, 1, tirNormal);
            glClearBufferfv(GL_COLOR, 2, tirModel);
            glClearBufferuiv(GL_COLOR, 5, tirIdentity);
            controlledGBuffer.EndGeometry();
        }
        FRayEffectInputs tirInputs = controlledInputs;
        tirInputs.scene = &tirScene;
        tirInputs.features.rayTracedReflections = false;
        tirInputs.features.rayTracedTranslucency = true;
        const auto tir33 = renderControlledPixel(controlledRays, tirInputs, true);
        const auto tir43 = computeQualityAvailable
            ? renderControlledPixel(computeControlledRays, tirInputs, true)
            : std::make_pair(false, glm::vec4(0.0f));
        check("GL33 exit-boundary TIR follows bounded internal continuation",
              tir33.first && tir33.second.b > 0.55f &&
              tir33.second.b > tir33.second.r * 3.0f);
        if (computeQualityAvailable)
            check("GL43 exit-boundary TIR matches GL33 rendered pixel",
                  tir43.first && tir43.second.b > 0.55f &&
                  glm::length(glm::vec3(tir43.second - tir33.second)) < 0.015f);
        std::printf("visual-probe exit-tir rgba=(%.6f,%.6f,%.6f,%.6f)\n",
            tir33.second.r, tir33.second.g, tir33.second.b, tir33.second.a);
        if (controlledGBuffer.BindForGeometry())
        {
            const GLfloat positionCoverage[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            const GLfloat geometricNormal[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat shadingNormal[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLuint primaryIdentity[4] = {71u, 72u, 0u, 0u};
            glClearBufferfv(GL_COLOR, 0, positionCoverage);
            glClearBufferfv(GL_COLOR, 1, geometricNormal);
            glClearBufferfv(GL_COLOR, 2, shadingNormal);
            glClearBufferuiv(GL_COLOR, 5, primaryIdentity);
            controlledGBuffer.EndGeometry();
        }

        // Non-casting dielectric surfaces are ignored wherever they occur in
        // the bounded shadow walk, without needing to discover a paired exit.
        UMesh nonCastingSheet;
        nonCastingSheet.vertices = {
            {{-2.0f, -2.0f, 2.0f}, {0.0f, 0.0f, -1.0f}, {}},
            {{ 2.0f, -2.0f, 2.0f}, {0.0f, 0.0f, -1.0f}, {}},
            {{ 0.0f,  2.0f, 2.0f}, {0.0f, 0.0f, -1.0f}, {}},
        };
        nonCastingSheet.indices = {0u, 1u, 2u};
        nonCastingSheet.FinalizeGeometry();
        std::unique_ptr<UMesh> castingVolume(
            UMesh::GenerateCube(glm::vec3(0.5f)));
        Material nonCastingGlass = glassMaterial;
        nonCastingGlass.castRayTracedShadows = false;
        FRenderMeshInstance nonCastingInstance;
        nonCastingInstance.mesh = &nonCastingSheet;
        nonCastingInstance.materialOverride = resolved(nonCastingGlass);
        nonCastingInstance.materialOverrideIdentity = 1u;
        nonCastingInstance.objectIdentity = 810u;
        FRenderMeshInstance castingInstance;
        castingInstance.mesh = castingVolume.get();
        castingInstance.modelTransform = glm::translate(
            glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        castingInstance.materialOverride = resolved(glassMaterial);
        castingInstance.materialOverrideIdentity = 2u;
        castingInstance.objectIdentity = 811u;
        FRenderScene shadowSkipScene;
        shadowSkipScene.camera.eye = glm::vec3(0.0f, 0.0f, 1.0f);
        shadowSkipScene.pointLights = {{glm::vec3(0.0f, 0.0f, 4.0f),
                                        glm::vec3(16.0f)}};
        FRayEffectInputs shadowSkipInputs = controlledInputs;
        shadowSkipInputs.scene = &shadowSkipScene;
        shadowSkipInputs.features.rayTracedShadows = true;
        shadowSkipInputs.features.rayTracedTranslucency = false;
        shadowSkipInputs.quality.shadowSamples = 1;
        shadowSkipInputs.quality.shadowSoftness = 0.0f;
        shadowSkipScene.meshes = {nonCastingInstance};
        const auto nonCastingFirst33 = renderControlledPixel(
            controlledRays, shadowSkipInputs, false);
        const auto nonCastingFirst43 = computeQualityAvailable
            ? renderControlledPixel(computeControlledRays, shadowSkipInputs, false)
            : std::make_pair(false, glm::vec4(0.0f));
        check("first non-casting glass surface is ignored on GL33",
              nonCastingFirst33.first &&
              nonCastingFirst33.second.r > 0.95f &&
              nonCastingFirst33.second.g > 0.95f &&
              nonCastingFirst33.second.b > 0.95f);
        if (computeQualityAvailable)
            check("GL43 first non-casting glass skip matches GL33",
                  nonCastingFirst43.first && nonCastingFirst43.second.r > 0.95f &&
                  nonCastingFirst43.second.g > 0.95f &&
                  nonCastingFirst43.second.b > 0.95f &&
                  glm::length(glm::vec3(nonCastingFirst43.second -
                                        nonCastingFirst33.second)) < 0.015f);
        shadowSkipScene.meshes = {castingInstance, nonCastingInstance};
        const auto nonCastingLater33 = renderControlledPixel(
            controlledRays, shadowSkipInputs, false);
        const auto nonCastingLater43 = computeQualityAvailable
            ? renderControlledPixel(computeControlledRays, shadowSkipInputs, false)
            : std::make_pair(false, glm::vec4(0.0f));
        check("colored glass volume casts Beer-Lambert transmissive shadow on GL33",
              nonCastingLater33.first && nonCastingLater33.second.r > 0.1f &&
              nonCastingLater33.second.g > nonCastingLater33.second.r * 1.5f &&
              nonCastingLater33.second.b > nonCastingLater33.second.g * 1.5f);
        if (computeQualityAvailable)
            check("GL43 colored transmissive shadow matches GL33",
                  nonCastingLater43.first &&
                  glm::length(glm::vec3(nonCastingLater43.second -
                                        nonCastingLater33.second)) < 0.015f);
        std::printf("visual-probe colored-transmissive-shadow rgb=(%.6f,%.6f,%.6f)\n",
            nonCastingLater33.second.r, nonCastingLater33.second.g,
            nonCastingLater33.second.b);

        controlledInputs.features.rayTracedTranslucency = false;
        controlledInputs.scene = &controlledScene;

        if (controlledGBuffer.BindForGeometry())
        {
            const GLfloat geometric[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat flatNormal[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            glClearBufferfv(GL_COLOR, 1, geometric);
            glClearBufferfv(GL_COLOR, 2, flatNormal);
            controlledGBuffer.EndGeometry();
        }
        controlledScene.pointLights = {{glm::vec3(0.0f, 0.0f, 4.0f),
            glm::vec3(8.0e-5f, 0.0f, 0.0f)}};
        controlledInputs.features.rayTracedReflections = false;
        controlledInputs.features.rayTracedShadows = true;
        controlledInputs.features.rayTracedGI = false;
        controlledInputs.quality.shadowSamples = 4;
        controlledInputs.quality.shadowSoftness = 0.0f;
        FRayEffectOutputs lowEnergy33, lowEnergy43;
        const bool lowEnergy33OK = controlledRays.RenderEffects(
            controlledInputs, lowEnergy33, &diagnostic);
        const bool lowEnergy43OK = computeQualityAvailable &&
            computeControlledRays.RenderEffects(
                controlledInputs, lowEnergy43, &diagnostic);
        const auto lowEnergy33Pixel = readTarget(
            lowEnergy33.shadowMaskTarget, GL_RGBA, 4, 1, 1);
        const auto lowEnergy43Pixel = readComputeTarget(
            lowEnergy43.shadowMaskTarget, GL_RGBA, 4, 1, 1);
        check("sub-epsilon nonzero Flat direct channels remain fully shadowable",
              lowEnergy33OK && lowEnergy33Pixel[0] < 0.01f &&
              std::fabs(lowEnergy33Pixel[1] - 1.0f) < 0.01f &&
              std::fabs(lowEnergy33Pixel[2] - 1.0f) < 0.01f);
        if (computeQualityAvailable)
            check("GL43 sub-epsilon Flat shadow ratio matches GL33",
                  lowEnergy43OK && nearImages(lowEnergy33Pixel, lowEnergy43Pixel));

        // Two equal low-energy red contributions produce a 5e-6 denominator.
        // The centered light is blocked while the offset light remains visible,
        // so shadowed energy is 2.5e-6 and the clamped-denominator ratio is .25.
        controlledScene.pointLights = {
            {glm::vec3(0.0f, 0.0f, 4.0f),
                glm::vec3(4.0e-5f, 0.0f, 0.0f)},
            {glm::vec3(8.0f, 0.0f, 4.0f),
                glm::vec3(4.472136e-4f, 0.0f, 0.0f)},
        };
        FRayEffectOutputs partialLowEnergy33, partialLowEnergy43;
        const bool partialLowEnergy33OK = controlledRays.RenderEffects(
            controlledInputs, partialLowEnergy33, &diagnostic);
        const bool partialLowEnergy43OK = computeQualityAvailable &&
            computeControlledRays.RenderEffects(
                controlledInputs, partialLowEnergy43, &diagnostic);
        const auto partialLowEnergy33Pixel = readTarget(
            partialLowEnergy33.shadowMaskTarget, GL_RGBA, 4, 1, 1);
        const auto partialLowEnergy43Pixel = readComputeTarget(
            partialLowEnergy43.shadowMaskTarget, GL_RGBA, 4, 1, 1);
        check("partial sub-epsilon Flat shadow uses clamped denominator",
              partialLowEnergy33OK &&
              std::fabs(partialLowEnergy33Pixel[0] - 0.25f) < 0.02f &&
              std::fabs(partialLowEnergy33Pixel[1] - 1.0f) < 0.01f &&
              std::fabs(partialLowEnergy33Pixel[2] - 1.0f) < 0.01f);
        if (computeQualityAvailable)
        {
            check("GL43 partial sub-epsilon Flat shadow uses clamped denominator",
                  partialLowEnergy43OK &&
                  std::fabs(partialLowEnergy43Pixel[0] - 0.25f) < 0.02f);
            check("partial sub-epsilon Flat shadow keeps GL parity",
                  partialLowEnergy43OK && nearImages(
                      partialLowEnergy33Pixel, partialLowEnergy43Pixel));
        }

        controlledSurface.vertices = {
            {glm::vec3(0.003f, -1.0f, -1.0f), glm::vec3(-1.0f, 0.0f, 0.0f), {}},
            {glm::vec3(0.003f,  1.0f, -1.0f), glm::vec3(-1.0f, 0.0f, 0.0f), {}},
            {glm::vec3(0.003f,  0.0f,  1.0f), glm::vec3(-1.0f, 0.0f, 0.0f), {}},
        };
        controlledSurface.MarkGeometryDirty();
        if (controlledGBuffer.BindForGeometry())
        {
            const GLfloat geometric[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat divergentShading[4] = {1.0f, 0.0f, 0.0f, 2.0f};
            glClearBufferfv(GL_COLOR, 1, geometric);
            glClearBufferfv(GL_COLOR, 2, divergentShading);
            controlledGBuffer.EndGeometry();
        }
        controlledScene.pointLights = {{glm::vec3(4.0f, 0.0f, 0.0f),
            glm::vec3(16.0f, 0.0f, 0.0f)}};
        FRayEffectOutputs geometricBias33, geometricBias43;
        const bool geometricBias33OK = controlledRays.RenderEffects(
            controlledInputs, geometricBias33, &diagnostic);
        const bool geometricBias43OK = computeQualityAvailable &&
            computeControlledRays.RenderEffects(
                controlledInputs, geometricBias43, &diagnostic);
        const auto geometricBias33Pixel = readTarget(
            geometricBias33.shadowMaskTarget, GL_RGBA, 4, 1, 1);
        const auto geometricBias43Pixel = readComputeTarget(
            geometricBias43.shadowMaskTarget, GL_RGBA, 4, 1, 1);
        check("divergent shading normal keeps shadow origin on geometric side",
              geometricBias33OK && geometricBias33Pixel[0] < 0.01f);
        if (computeQualityAvailable)
            check("GL43 divergent-normal shadow bias matches GL33",
                  geometricBias43OK &&
                  nearImages(geometricBias33Pixel, geometricBias43Pixel));

        controlledSurface.vertices = {
            {glm::vec3(-2.0f, -2.0f, -100.0f), glm::vec3(0.0f, 0.0f, 1.0f), {}},
            {glm::vec3( 2.0f, -2.0f, -100.0f), glm::vec3(0.0f, 0.0f, 1.0f), {}},
            {glm::vec3( 0.0f,  2.0f, -100.0f), glm::vec3(0.0f, 0.0f, 1.0f), {}},
        };
        controlledSurface.MarkGeometryDirty();
        if (controlledGBuffer.BindForGeometry())
        {
            const GLfloat geometric[4] = {0.0f, 1.0f, 0.0f, 0.0f};
            const GLfloat oppositeShading[4] = {0.0f, -1.0f, 0.0f, 2.0f};
            glClearBufferfv(GL_COLOR, 1, geometric);
            glClearBufferfv(GL_COLOR, 2, oppositeShading);
            controlledGBuffer.EndGeometry();
        }
        controlledScene.pointLights.clear();
        controlledScene.environment.tint = glm::vec3(1.0f);
        controlledScene.environment.horizon = glm::vec3(0.0f);
        controlledScene.environment.zenith = glm::vec3(1.0f);
        controlledScene.environment.exponent = 1.0f;
        controlledInputs.features.rayTracedShadows = false;
        controlledInputs.features.rayTracedGI = true;
        controlledInputs.quality.giSamples = 32;
        controlledInputs.quality.giBounces = 0;
        FRayEffectOutputs geometricGI33, geometricGI43;
        const bool geometricGI33OK = controlledRays.RenderEffects(
            controlledInputs, geometricGI33, &diagnostic);
        const bool geometricGI43OK = computeQualityAvailable &&
            computeControlledRays.RenderEffects(
                controlledInputs, geometricGI43, &diagnostic);
        const auto geometricGI33Pixel = readTarget(
            geometricGI33.globalIlluminationTarget, GL_RGBA, 4, 1, 1);
        const auto geometricGI43Pixel = readComputeTarget(
            geometricGI43.globalIlluminationTarget, GL_RGBA, 4, 1, 1);
        check("divergent shading normal keeps GI hemisphere on geometric side",
              geometricGI33OK && geometricGI33Pixel[0] > 0.6f);
        if (computeQualityAvailable)
            check("GL43 divergent-normal GI hemisphere matches GL33",
                  geometricGI43OK &&
                  nearImages(geometricGI33Pixel, geometricGI43Pixel));

        controlledSurface.vertices = {
            {glm::vec3(-2.0f, -2.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f), {}},
            {glm::vec3( 2.0f, -2.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f), {}},
            {glm::vec3( 0.0f,  2.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f), {}},
        };
        controlledSurface.MarkGeometryDirty();
        if (controlledGBuffer.BindForGeometry())
        {
            const GLfloat geometric[4] = {0.0f, 0.0f, 1.0f, 0.0f};
            const GLfloat phongNormal[4] = {0.0f, 0.0f, 1.0f, 2.0f};
            glClearBufferfv(GL_COLOR, 1, geometric);
            glClearBufferfv(GL_COLOR, 2, phongNormal);
            controlledGBuffer.EndGeometry();
        }
        controlledScene.environment.tint = glm::vec3(0.0f);
        controlledScene.environment.horizon = glm::vec3(0.0f);
        controlledScene.environment.zenith = glm::vec3(0.0f);
        controlledScene.pointLights.clear();
        controlledInputs.features.rayTracedGI = false;
        controlledInputs.features.rayTracedShadows = true;
        controlledInputs.quality.giSamples = 0;

        auto readControlledShadow = [&](int lightCount, int samples,
                                        float softness)
        {
            controlledScene.pointLights.clear();
            for (int light = 0; light < lightCount; ++light)
                controlledScene.pointLights.push_back({
                    light < 8 ? glm::vec3(0.0f, 0.0f, 4.0f)
                              : glm::vec3(8.0f, 0.0f, 4.0f),
                    light < 8 ? glm::vec3(1.0f, 1.0f, 0.0f)
                              : glm::vec3(0.0f, 1.0f, 0.0f)});
            controlledInputs.features.rayTracedReflections = false;
            controlledInputs.features.rayTracedShadows = true;
            controlledInputs.quality.shadowSamples = samples;
            controlledInputs.quality.shadowSoftness = softness;
            FRayEffectOutputs output;
            glm::vec4 pixel(-1.0f);
            if (controlledRays.RenderEffects(controlledInputs, output, &diagnostic) &&
                output.shadowMaskTarget)
            {
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
                    output.shadowMaskTarget->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, &pixel);
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            return pixel;
        };
        auto readComputeControlledShadow = [&](int lightCount, int samples,
                                               float softness)
        {
            controlledScene.pointLights.clear();
            for (int light = 0; light < lightCount; ++light)
                controlledScene.pointLights.push_back({
                    light < 8 ? glm::vec3(0.0f, 0.0f, 4.0f)
                              : glm::vec3(8.0f, 0.0f, 4.0f),
                    light < 8 ? glm::vec3(1.0f, 1.0f, 0.0f)
                              : glm::vec3(0.0f, 1.0f, 0.0f)});
            controlledInputs.features.rayTracedReflections = false;
            controlledInputs.features.rayTracedShadows = true;
            controlledInputs.quality.shadowSamples = samples;
            controlledInputs.quality.shadowSoftness = softness;
            FRayEffectOutputs output;
            glm::vec4 pixel(-1.0f);
            if (computeControlledRays.RenderEffects(
                    controlledInputs, output, &diagnostic) &&
                output.shadowMaskTarget)
            {
                glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(
                    output.shadowMaskTarget->identity));
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, &pixel);
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            return pixel;
        };
        const glm::vec4 firstEightMask = readControlledShadow(8, 1, 0.0f);
        const glm::vec4 allSixteenMask = readControlledShadow(16, 1, 0.0f);
        check("shadow output accumulates unblocked lights 9 through 16 per channel",
              firstEightMask.r < 0.001f && firstEightMask.g < 0.001f &&
              allSixteenMask.r < 0.001f && allSixteenMask.g > 0.01f);
        if (computeQualityAvailable)
        {
            const glm::vec4 computeFirstEightMask =
                readComputeControlledShadow(8, 1, 0.0f);
            const glm::vec4 computeAllSixteenMask =
                readComputeControlledShadow(16, 1, 0.0f);
            check("GL43 shadow contribution from lights 9 through 16 matches GL33",
                  glm::length(glm::vec3(firstEightMask - computeFirstEightMask)) <
                      0.015f &&
                  glm::length(glm::vec3(allSixteenMask - computeAllSixteenMask)) <
                      0.015f);
        }
        controlledSurface.vertices[0].position = glm::vec3(-0.35f, -0.3f, 2.0f);
        controlledSurface.vertices[1].position = glm::vec3( 0.35f, -0.3f, 2.0f);
        controlledSurface.vertices[2].position = glm::vec3( 0.0f,   0.4f, 2.0f);
        controlledSurface.MarkGeometryDirty();
        const float oneShadowSample = readControlledShadow(1, 1, 0.2f).r;
        const float sixteenShadowSamples = readControlledShadow(1, 16, 0.2f).r;
        check("maximum shadow samples change controlled soft-shadow visibility",
              oneShadowSample >= 0.0f && sixteenShadowSamples > 0.0f &&
              sixteenShadowSamples < 1.0f &&
              std::fabs(oneShadowSample - sixteenShadowSamples) > 0.001f);
        if (computeQualityAvailable)
        {
            const float computeOneShadowSample =
                readComputeControlledShadow(1, 1, 0.2f).r;
            const float computeSixteenShadowSamples =
                readComputeControlledShadow(1, 16, 0.2f).r;
            check("GL43 maximum shadow samples match GL33 controlled visibility",
                  std::fabs(oneShadowSample - computeOneShadowSample) < 0.015f &&
                  std::fabs(sixteenShadowSamples -
                            computeSixteenShadowSamples) < 0.015f);
        }
        computeControlledRays.Shutdown();
        controlledRays.Shutdown();
        controlledGBuffer.Release();

        glDrawBuffer(GL_NONE);
        glViewport(3, 4, 17, 19);
        glEnable(GL_RASTERIZER_DISCARD);
        glEnable(GL_STENCIL_TEST);
        glEnable(GL_SCISSOR_TEST);
        glScissor(7, 8, 1, 1);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_FALSE);
        glEnable(GL_CULL_FACE);
        glEnable(GL_FRAMEBUFFER_SRGB);
        glDepthRange(0.2, 0.8);
        glPolygonMode(GL_FRONT, GL_LINE);
        glPolygonMode(GL_BACK, GL_POINT);
        glFrontFace(GL_CW);
        glEnablei(GL_BLEND, 0);
        glColorMaski(0, GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
        GLuint hostileTBO = 0;
        glGenBuffers(1, &hostileTBO);
        glBindBuffer(GL_TEXTURE_BUFFER, hostileTBO);
        const float hostileSentinel = 19.0f;
        glBufferData(GL_TEXTURE_BUFFER, sizeof(hostileSentinel), &hostileSentinel,
            GL_STATIC_DRAW);
        GLint combinedTextureUnits = 0;
        glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &combinedTextureUnits);
        const int hostileUnit = combinedTextureUnits > 16 ? combinedTextureUnits - 1 : 15;
        GLuint hostileTextures[3] = {}, hostileSampler = 0;
        glGenTextures(3, hostileTextures);
        glGenSamplers(1, &hostileSampler);
        glActiveTexture(GL_TEXTURE0 + hostileUnit);
        const unsigned char hostilePixel[4] = {17u, 43u, 91u, 255u};
        glBindTexture(GL_TEXTURE_2D, hostileTextures[0]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA,
            GL_UNSIGNED_BYTE, hostilePixel);
        glBindTexture(GL_TEXTURE_2D_ARRAY, hostileTextures[1]);
        glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA,
            GL_UNSIGNED_BYTE, hostilePixel);
        glBindTexture(GL_TEXTURE_BUFFER, hostileTextures[2]);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_R32F, hostileTBO);
        glBindSampler(hostileUnit, hostileSampler);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
        constexpr GLenum testShaderStorageBuffer = 0x90D2;
        constexpr GLenum testShaderStorageBufferBinding = 0x90D3;
        constexpr GLenum testShaderStorageBufferStart = 0x90D4;
        constexpr GLenum testShaderStorageBufferSize = 0x90D5;
        GLuint hostileSSBOs[2] = {};
        GLuint hostileImageTexture = 0;
        if (computeQualityAvailable)
        {
            glGenBuffers(2, hostileSSBOs);
            const float hostileSSBOData[16] = {19.0f};
            glBindBuffer(testShaderStorageBuffer, hostileSSBOs[0]);
            glBufferData(testShaderStorageBuffer, sizeof(hostileSSBOData),
                hostileSSBOData, GL_STATIC_DRAW);
            glBindBufferRange(testShaderStorageBuffer, 0, hostileSSBOs[0], 0,
                sizeof(float) * 4);
            glBindBuffer(testShaderStorageBuffer, hostileSSBOs[1]);
            glBufferData(testShaderStorageBuffer, sizeof(hostileSSBOData),
                hostileSSBOData, GL_STATIC_DRAW);
            glGenTextures(1, &hostileImageTexture);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, hostileImageTexture);
            const float hostileImagePixel = 0.625f;
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 1, 1, 0, GL_RED,
                GL_FLOAT, &hostileImagePixel);
            glBindImageTexture(0, hostileImageTexture, 0, GL_FALSE, 0,
                GL_READ_ONLY, GL_R32F);
            glActiveTexture(GL_TEXTURE0 + hostileUnit);
        }
        scene.meshes.front().materialOverride->ao += 0.001f;
        FRayEffectOutputs hostile;
        UGL33RayTracingBackend hostileRays;
        FRayEffectInputs hostileInputs;
        hostileInputs.gbuffer = &gbuffer;
        // Reuse the controlled 3x2 + 7x5 material scene so unpack=8 would
        // corrupt its odd-width padded atlas unless the backend normalizes it.
        hostileInputs.scene = &controlledScene;
        hostileInputs.features.rayTracing = true;
        hostileInputs.features.rayTracedShadows = true;
        hostileInputs.quality = quality;
        hostileInputs.width = hostileInputs.height = 3;
        hostileInputs.contextGeneration = ContextGeneration();
        const bool hostileOK = hostileRays.RenderEffects(
            hostileInputs, hostile, &diagnostic);
        GLint restoredDrawBuffer = 0, restoredViewport[4] = {}, restoredPolygon[2] = {};
        GLint restoredFrontFace = 0, restoredDepthFunction = 0;
        GLint restoredTBO = 0, restoredActiveTexture = 0, restoredTexture2D = 0;
        GLint restoredTextureArray = 0, restoredTextureBuffer = 0;
        GLint restoredSampler = 0, restoredUnpackAlignment = 0;
        GLdouble restoredDepthRange[2] = {};
        GLboolean restoredDepthMask = GL_TRUE, restoredColorMask[4] = {};
        glGetIntegerv(GL_DRAW_BUFFER0, &restoredDrawBuffer);
        glGetIntegerv(GL_VIEWPORT, restoredViewport);
        glGetIntegerv(GL_POLYGON_MODE, restoredPolygon);
        glGetIntegerv(GL_FRONT_FACE, &restoredFrontFace);
        glGetIntegerv(GL_DEPTH_FUNC, &restoredDepthFunction);
        glGetDoublev(GL_DEPTH_RANGE, restoredDepthRange);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &restoredDepthMask);
        glGetBooleani_v(GL_COLOR_WRITEMASK, 0, restoredColorMask);
        glGetIntegerv(0x8C2A, &restoredTBO);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &restoredActiveTexture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &restoredTexture2D);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &restoredTextureArray);
        glGetIntegerv(GL_TEXTURE_BINDING_BUFFER, &restoredTextureBuffer);
        glGetIntegeri_v(GL_SAMPLER_BINDING, hostileUnit, &restoredSampler);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &restoredUnpackAlignment);
        unsigned char restoredHostilePixel[4] = {};
        glBindTexture(GL_TEXTURE_2D, hostileTextures[0]);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
            restoredHostilePixel);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(restoredTexture2D));
        check("ray pass normalizes hostile state and restores it", hostileOK &&
              restoredDrawBuffer == GL_NONE && restoredViewport[0] == 3 &&
              restoredViewport[1] == 4 && restoredViewport[2] == 17 &&
              restoredViewport[3] == 19 && restoredPolygon[0] == GL_LINE &&
              restoredPolygon[1] == GL_POINT && restoredFrontFace == GL_CW &&
              restoredDepthFunction == GL_GREATER && restoredDepthMask == GL_FALSE &&
              std::fabs(restoredDepthRange[0] - 0.2) < 0.000001 &&
              std::fabs(restoredDepthRange[1] - 0.8) < 0.000001 &&
              restoredColorMask[0] == GL_FALSE && restoredColorMask[1] == GL_TRUE &&
              restoredColorMask[2] == GL_FALSE && restoredColorMask[3] == GL_TRUE &&
              glIsEnabled(GL_RASTERIZER_DISCARD) && glIsEnabled(GL_STENCIL_TEST) &&
              glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_DEPTH_TEST) &&
              glIsEnabled(GL_CULL_FACE) && glIsEnabled(GL_FRAMEBUFFER_SRGB) &&
              glIsEnabledi(GL_BLEND, 0) &&
              restoredTBO == static_cast<GLint>(hostileTBO) &&
              restoredActiveTexture == GL_TEXTURE0 + hostileUnit &&
              restoredTexture2D == static_cast<GLint>(hostileTextures[0]) &&
              restoredTextureArray == static_cast<GLint>(hostileTextures[1]) &&
              restoredTextureBuffer == static_cast<GLint>(hostileTextures[2]) &&
              restoredSampler == static_cast<GLint>(hostileSampler) &&
              restoredUnpackAlignment == 8 &&
              std::equal(std::begin(hostilePixel), std::end(hostilePixel),
                         std::begin(restoredHostilePixel)));
        if (computeQualityAvailable)
        {
            GLuint hostilePixelUnpackBuffer = 0;
            glGenBuffers(1, &hostilePixelUnpackBuffer);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, hostilePixelUnpackBuffer);
            const unsigned char hostileUnpackBytes[4] = {1u, 2u, 3u, 4u};
            glBufferData(GL_PIXEL_UNPACK_BUFFER, sizeof(hostileUnpackBytes),
                hostileUnpackBytes, GL_STATIC_DRAW);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 17);
            glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 19);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS, 3);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, 5);
            glPixelStorei(GL_UNPACK_SKIP_IMAGES, 7);
            UGL43RayTracingBackend computeHostileRays;
            FRayEffectOutputs computeHostileOutput;
            const bool computeHostileOK = computeHostileRays.RenderEffects(
                hostileInputs, computeHostileOutput, &diagnostic);
            GLint restoredGenericSSBO = 0, restoredIndexedSSBO = 0;
            GLint64 restoredIndexedSSBOStart = -1;
            GLint64 restoredIndexedSSBOSize = -1;
            GLint restoredImageName = 0, restoredImageAccess = 0;
            GLint restoredImageFormat = 0;
            glGetIntegerv(testShaderStorageBufferBinding,
                &restoredGenericSSBO);
            glGetIntegeri_v(testShaderStorageBufferBinding, 0,
                &restoredIndexedSSBO);
            glGetInteger64i_v(testShaderStorageBufferStart, 0,
                &restoredIndexedSSBOStart);
            glGetInteger64i_v(testShaderStorageBufferSize, 0,
                &restoredIndexedSSBOSize);
            glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 0, &restoredImageName);
            glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS, 0,
                &restoredImageAccess);
            glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT, 0,
                &restoredImageFormat);
            GLint computeRestoredActiveTexture = 0;
            GLint computeRestoredUnpackAlignment = 0;
            GLint computeRestoredPixelUnpackBuffer = 0;
            GLint computeRestoredUnpackRowLength = 0;
            GLint computeRestoredUnpackImageHeight = 0;
            GLint computeRestoredUnpackSkipPixels = 0;
            GLint computeRestoredUnpackSkipRows = 0;
            GLint computeRestoredUnpackSkipImages = 0;
            glGetIntegerv(GL_ACTIVE_TEXTURE, &computeRestoredActiveTexture);
            glGetIntegerv(GL_UNPACK_ALIGNMENT,
                &computeRestoredUnpackAlignment);
            glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,
                &computeRestoredPixelUnpackBuffer);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH,
                &computeRestoredUnpackRowLength);
            glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT,
                &computeRestoredUnpackImageHeight);
            glGetIntegerv(GL_UNPACK_SKIP_PIXELS,
                &computeRestoredUnpackSkipPixels);
            glGetIntegerv(GL_UNPACK_SKIP_ROWS,
                &computeRestoredUnpackSkipRows);
            glGetIntegerv(GL_UNPACK_SKIP_IMAGES,
                &computeRestoredUnpackSkipImages);
            check("GL43 restores hostile indexed SSBO image and pixel-store state",
                  computeHostileOK && computeHostileOutput.shadowMaskTarget &&
                  restoredGenericSSBO == static_cast<GLint>(hostileSSBOs[1]) &&
                  restoredIndexedSSBO == static_cast<GLint>(hostileSSBOs[0]) &&
                  restoredIndexedSSBOStart == 0 &&
                  restoredIndexedSSBOSize == sizeof(float) * 4 &&
                  restoredImageName == static_cast<GLint>(hostileImageTexture) &&
                  restoredImageAccess == GL_READ_ONLY &&
                  restoredImageFormat == GL_R32F &&
                  computeRestoredActiveTexture == GL_TEXTURE0 + hostileUnit &&
                  computeRestoredUnpackAlignment == 8 &&
                  computeRestoredPixelUnpackBuffer ==
                      static_cast<GLint>(hostilePixelUnpackBuffer) &&
                  computeRestoredUnpackRowLength == 17 &&
                  computeRestoredUnpackImageHeight == 19 &&
                  computeRestoredUnpackSkipPixels == 3 &&
                  computeRestoredUnpackSkipRows == 5 &&
                  computeRestoredUnpackSkipImages == 7 &&
                  computeHostileRays.Stats().memoryBarriers == 1u);

            computeHostileRays.InjectNextUploadFailureForTesting();
            controlledScene.meshes.front().modelTransform[3].x += 0.01f;
            FRayEffectOutputs computeHostileFailure;
            const bool computeHostileFailed = !computeHostileRays.RenderEffects(
                hostileInputs, computeHostileFailure, &diagnostic);
            glGetIntegerv(testShaderStorageBufferBinding,
                &restoredGenericSSBO);
            glGetIntegeri_v(GL_IMAGE_BINDING_NAME, 0, &restoredImageName);
            glGetIntegerv(GL_UNPACK_ALIGNMENT,
                &computeRestoredUnpackAlignment);
            glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,
                &computeRestoredPixelUnpackBuffer);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH,
                &computeRestoredUnpackRowLength);
            glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT,
                &computeRestoredUnpackImageHeight);
            glGetIntegerv(GL_UNPACK_SKIP_PIXELS,
                &computeRestoredUnpackSkipPixels);
            glGetIntegerv(GL_UNPACK_SKIP_ROWS,
                &computeRestoredUnpackSkipRows);
            glGetIntegerv(GL_UNPACK_SKIP_IMAGES,
                &computeRestoredUnpackSkipImages);
            check("failed GL43 upload is transactional and restores hostile state",
                  computeHostileFailed &&
                  !computeHostileFailure.shadowMaskTarget &&
                  restoredGenericSSBO == static_cast<GLint>(hostileSSBOs[1]) &&
                  restoredImageName == static_cast<GLint>(hostileImageTexture) &&
                  computeRestoredUnpackAlignment == 8 &&
                  computeRestoredPixelUnpackBuffer ==
                      static_cast<GLint>(hostilePixelUnpackBuffer) &&
                  computeRestoredUnpackRowLength == 17 &&
                  computeRestoredUnpackImageHeight == 19 &&
                  computeRestoredUnpackSkipPixels == 3 &&
                  computeRestoredUnpackSkipRows == 5 &&
                  computeRestoredUnpackSkipImages == 7);
            computeHostileRays.Shutdown();
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
            glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
            glDeleteBuffers(1, &hostilePixelUnpackBuffer);
        }
        UGL33RayTracingBackend hostileFailureRays;
        hostileFailureRays.InjectNextUploadFailureForTesting();
        FRayEffectOutputs hostileFailureOutput;
        const bool hostileFailure = !hostileFailureRays.RenderEffects(
            hostileInputs, hostileFailureOutput, &diagnostic);
        GLint failedActiveTexture = 0, failedTexture2D = 0;
        GLint failedTextureArray = 0, failedTextureBuffer = 0;
        GLint failedSampler = 0, failedUnpackAlignment = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &failedActiveTexture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &failedTexture2D);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &failedTextureArray);
        glGetIntegerv(GL_TEXTURE_BINDING_BUFFER, &failedTextureBuffer);
        glGetIntegeri_v(GL_SAMPLER_BINDING, hostileUnit, &failedSampler);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &failedUnpackAlignment);
        check("failed ray upload restores high texture-unit and pixel-store state",
              hostileFailure && !hostileFailureOutput.shadowMaskTarget &&
              failedActiveTexture == GL_TEXTURE0 + hostileUnit &&
              failedTexture2D == static_cast<GLint>(hostileTextures[0]) &&
              failedTextureArray == static_cast<GLint>(hostileTextures[1]) &&
              failedTextureBuffer == static_cast<GLint>(hostileTextures[2]) &&
              failedSampler == static_cast<GLint>(hostileSampler) &&
              failedUnpackAlignment == 8);
        glDrawBuffer(GL_BACK); glViewport(0, 0, 64, 64);
        glDisable(GL_RASTERIZER_DISCARD); glDisable(GL_STENCIL_TEST);
        glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE); glDisable(GL_CULL_FACE); glDisable(GL_FRAMEBUFFER_SRGB);
        glDepthRange(0.0, 1.0); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glFrontFace(GL_CCW); glDisablei(GL_BLEND, 0);
        glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glBindBuffer(GL_TEXTURE_BUFFER, 0);
        if (computeQualityAvailable)
        {
            glBindBufferBase(testShaderStorageBuffer, 0, 0);
            glBindBuffer(testShaderStorageBuffer, 0);
            glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
        }
        hostileFailureRays.Shutdown();
        hostileRays.Shutdown();
        glBindSampler(hostileUnit, 0);
        glDeleteSamplers(1, &hostileSampler);
        glDeleteTextures(3, hostileTextures);
        glDeleteTextures(1, &hostileImageTexture);
        glDeleteBuffers(1, &hostileTBO);
        glDeleteBuffers(2, hostileSSBOs);
        glActiveTexture(GL_TEXTURE0);

        scene.meshes.front().modelTransform[3].x += 0.125f;
        rays.InjectNextUploadFailureForTesting();
        FRayEffectOutputs failedUpload, retriedUpload;
        const std::uint64_t uploadsBeforeFailure = rays.Stats().sceneUploads;
        const bool uploadFailed = !execute(true, false, false, failedUpload);
        const bool uploadRetried = execute(true, false, false, retriedUpload);
        check("failed scene upload is transactional and retries", uploadFailed &&
              !failedUpload.shadowMaskTarget && uploadRetried &&
              retriedUpload.shadowMaskTarget &&
              rays.Stats().sceneUploads == uploadsBeforeFailure + 1u);

        class FFailOnceGLFactory final : public IRayTracingBackendFactory
        {
        public:
            std::unique_ptr<IRayTracingBackend> Create(
                ERayBackendKind backend, std::string* error) override
            {
                if (backend != ERayBackendKind::OpenGLCompatible)
                {
                    if (error) *error = "only GL33 is expected by this probe";
                    return {};
                }
                auto result = std::make_unique<UGL33RayTracingBackend>();
                result->InjectNextUploadFailureForTesting();
                return result;
            }
        } failOnceFactory;
        class FCountingWarnings final : public IRayEffectsWarningSink
        {
        public:
            void Warn(const std::string&) override { ++count; }
            int count = 0;
        } schedulerWarnings;
        FRayEffectsScheduler retryScheduler(failOnceFactory, schedulerWarnings);
        FBackendSelection retrySelection;

        retrySelection.selected = ERayBackendKind::OpenGLCompatible;


        FRayEffectInputs retryInputs;
        retryInputs.gbuffer = &gbuffer;
        retryInputs.scene = &scene;
        retryInputs.features.rayTracing = true;
        retryInputs.features.rayTracedShadows = true;
        retryInputs.features.rayTracedTranslucency = false;
        retryInputs.quality = quality;
        retryInputs.width = retryInputs.height = 64;
        retryInputs.contextGeneration = ContextGeneration();
        FRayEffectOutputs schedulerFailure, schedulerRetry;
        const bool schedulerNeutral = retryScheduler.Execute(
            retryInputs, retrySelection, schedulerFailure);
        check("failed real effect pass exposes disabled effective backend with persistent reason",
              retryScheduler.ActiveKind() == ERayBackendKind::None &&
              retryScheduler.BackendReason().find("retaining raster") != std::string::npos);
        check("GL33 failed upload counts allocated rollback objects",
              retryScheduler.Stats().resourceAllocations == 23u &&
              retryScheduler.Stats().sceneUploads == 0u);
        const auto gl33FailedWork = retryScheduler.Stats();
        check("GL33 failed scene retains attempts but commits no GPU scene",
              gl33FailedWork.sceneUploadAttempts == 1 && gl33FailedWork.blasUploadAttempts == 1 &&
              gl33FailedWork.instanceUploadAttempts == 1 && gl33FailedWork.materialUploadAttempts == 1 &&
              gl33FailedWork.bufferUploadCalls == 7 && gl33FailedWork.textureUploadCalls == 4 &&
              gl33FailedWork.releasedResources == 17 && retryScheduler.ActiveBackend()->Stats().residentBLAS == 0);
        const bool schedulerRecovered = retryScheduler.Execute(
            retryInputs, retrySelection, schedulerRetry);
        check("scheduler retries a transactional real-GL upload failure next frame",
              schedulerNeutral && !schedulerFailure.shadowMaskTarget &&
              schedulerRecovered && schedulerRetry.shadowMaskTarget &&
              schedulerWarnings.count == 1 &&
              retryScheduler.Stats().backendCalls == 2u);
        check("GL33 retry performs a second real upload and commits only once",
              retryScheduler.Stats().sceneUploadAttempts == 2 && retryScheduler.Stats().sceneUploads == 1 &&
              retryScheduler.Stats().bufferUploadCalls == 14 && retryScheduler.Stats().textureUploadCalls == 5 &&
              retryScheduler.Stats().resourceAllocations == gl33FailedWork.resourceAllocations + 15 &&
              retryScheduler.ActiveBackend()->Stats().residentBLAS > 0);
        retryScheduler.Shutdown();
        check("GL33 scheduler shutdown includes rollback and live-object deletion",
              retryScheduler.Stats().resourceAllocations == retryScheduler.Stats().releasedResources);

        if (computeQualityAvailable)
        {
            int autoCompatibleCreates = 0;
            int autoComputeCreates = 0;
            FOpenGLRayTracingBackendFactory autoInitFailureFactory(
                [&]()
                {
                    ++autoCompatibleCreates;
                    return std::make_unique<UGL33RayTracingBackend>();
                },
                [&]()
                {
                    ++autoComputeCreates;
                    auto backend = std::make_unique<UGL43RayTracingBackend>();
                    backend->InjectNextInitializationFailureForTesting();
                    return backend;
                });
            FCountingWarnings autoWarnings;
            FRayEffectsScheduler autoFallbackScheduler(
                autoInitFailureFactory, autoWarnings);
            const FBackendSelection autoComputeSelection{ERayBackendKind::OpenGLCompute, {}};
            FRayEffectOutputs autoFallbackFirst, autoFallbackSecond;
            const bool autoFallbackFirstOK = autoFallbackScheduler.Execute(
                retryInputs, autoComputeSelection, autoFallbackFirst);
            const bool autoFallbackSecondOK = autoFallbackScheduler.Execute(
                retryInputs, autoComputeSelection, autoFallbackSecond);
            check("OpenGL 4.3 initialization failure falls back to OpenGL 3.3 once",
                  autoFallbackFirstOK && autoFallbackSecondOK &&
                  autoFallbackFirst.shadowMaskTarget &&
                  autoFallbackSecond.shadowMaskTarget &&
                  autoComputeCreates == 1 && autoCompatibleCreates == 1 &&
                  autoWarnings.count == 1 &&
                  dynamic_cast<UGL33RayTracingBackend*>(
                      autoFallbackScheduler.ActiveBackend()));
            const auto& fallbackStats = autoFallbackScheduler.Stats();
            const auto* fragmentBackend = autoFallbackScheduler.ActiveBackend();
            check("failed OpenGL 4.3 shader and program are allocated and released before fallback",
                  fragmentBackend &&
                  fallbackStats.resourceAllocations == fragmentBackend->Stats().resourceAllocations + 2 &&
                  fallbackStats.releasedResources == fragmentBackend->Stats().releasedResources + 2);
            const auto activeKind = autoFallbackScheduler.ActiveKind();
            const auto& fallbackReason = autoFallbackScheduler.BackendReason();
            check("render-thread evidence accepts the observed initialization fallback and its ray draws",
                  MatchesRayEvidence(autoComputeSelection.selected, activeKind, fallbackStats.rayDraws, fallbackReason) &&
                  !MatchesRayEvidence(autoComputeSelection.selected, activeKind, 0, fallbackReason) &&
                  !MatchesRayEvidence(autoComputeSelection.selected, activeKind, fallbackStats.rayDraws, ""));
            autoFallbackScheduler.Shutdown();
            check("fallback shutdown releases all GL ray resources",
                  fallbackStats.resourceAllocations == fallbackStats.releasedResources);

            int retryComputeCreates = 0;
            FOpenGLRayTracingBackendFactory computeRetryFactory(
                [] { return std::make_unique<UGL33RayTracingBackend>(); },
                [&]()
                {
                    ++retryComputeCreates;
                    auto backend = std::make_unique<UGL43RayTracingBackend>();
                    backend->InjectNextUploadFailureForTesting();
                    return backend;
                });
            FCountingWarnings computeRetryWarnings;
            FRayEffectsScheduler computeRetryScheduler(
                computeRetryFactory, computeRetryWarnings);
            FRayEffectOutputs computeRetryFirst, computeRetrySecond;
            const bool computeRetryFirstOK = computeRetryScheduler.Execute(
                retryInputs, autoComputeSelection, computeRetryFirst);
            check("GL43 failed upload counts allocated rollback objects",
                  computeRetryScheduler.Stats().resourceAllocations == 14u &&
                  computeRetryScheduler.Stats().sceneUploads == 0u);
            const auto gl43FailedWork = computeRetryScheduler.Stats();
            check("GL43 failed scene retains attempts but commits no GPU scene",
                  gl43FailedWork.sceneUploadAttempts == 1 && gl43FailedWork.blasUploadAttempts == 1 &&
                  gl43FailedWork.instanceUploadAttempts == 1 && gl43FailedWork.materialUploadAttempts == 1 &&
                  gl43FailedWork.bufferUploadCalls == 8 && gl43FailedWork.textureUploadCalls == 4 &&
                  gl43FailedWork.releasedResources == 10 && computeRetryScheduler.ActiveBackend()->Stats().residentBLAS == 0);
            const bool computeRetrySecondOK = computeRetryScheduler.Execute(
                retryInputs, autoComputeSelection, computeRetrySecond);
            check("scheduler retries transactional GL43 upload failure next frame",
                  computeRetryFirstOK && computeRetrySecondOK &&
                  !computeRetryFirst.shadowMaskTarget &&
                  computeRetrySecond.shadowMaskTarget &&
                  retryComputeCreates == 1 &&
                  computeRetryWarnings.count == 1 &&
                  computeRetryScheduler.Stats().backendCalls == 2u);
            check("GL43 retry performs a second real upload and commits only once",
                  computeRetryScheduler.Stats().sceneUploadAttempts == 2 && computeRetryScheduler.Stats().sceneUploads == 1 &&
                  computeRetryScheduler.Stats().bufferUploadCalls == 16 && computeRetryScheduler.Stats().textureUploadCalls == 5 &&
                  computeRetryScheduler.Stats().resourceAllocations == gl43FailedWork.resourceAllocations + 9 &&
                  computeRetryScheduler.ActiveBackend()->Stats().residentBLAS > 0);
            computeRetryScheduler.Shutdown();
            check("GL43 scheduler shutdown includes rollback and live-object deletion",
                  computeRetryScheduler.Stats().resourceAllocations == computeRetryScheduler.Stats().releasedResources);
        }


        // Real backend operations run before rejection. Counters must retain the
        // rejected work, while committed revisions and prior output identities survive.
        for (bool compute : {false, true})
        {
            if (compute && !computeQualityAvailable) continue;
            UGL33RayTracingBackend fault33;
            UGL43RayTracingBackend fault43;
            IRayTracingBackend& backend = compute ? static_cast<IRayTracingBackend&>(fault43) :
                static_cast<IRayTracingBackend&>(fault33);
            bool rejectedInit = false;
            if (compute) {
                fault43.InjectNextInitializationFailureForTesting();
                rejectedInit = !backend.Init(ContextGeneration(), &diagnostic);
            } else {
                FScopedRejectedDeveloperLink rejection;
                rejectedInit = !backend.Init(ContextGeneration(), &diagnostic);
                check("GL33 rejected link deletes its real program", developerRejectedProgram &&
                      !glIsProgram(developerRejectedProgram));
            }
            const auto initFailed = backend.Stats();
            check("rejected ray Init counts and releases every created shader/program",
                  rejectedInit && initFailed.resourceAllocations == (compute ? 2u : 3u) &&
                  initFailed.releasedResources == initFailed.resourceAllocations &&
                  initFailed.ownedOutputTextures == 0 && initFailed.residentBLAS == 0);
            check("ray Init retry records a second real attempt",
                  backend.Init(ContextGeneration(), &diagnostic) &&
                  backend.Stats().resourceAllocations == initFailed.resourceAllocations + (compute ? 2u : 4u));
            FRayEffectInputs faultInputs = retryInputs;
            FRayEffectOutputs prior, rejected, recovered;
            check("fault telemetry fixture commits initial scene", backend.RenderEffects(faultInputs, prior, &diagnostic));
            const auto beforeOutput = backend.Stats();
            const auto oldTexture = static_cast<GLuint>(prior.shadowMaskTarget->identity);
            faultInputs.width = 96;
            glEnable(0xffffffffu); // Real GL error rejected after real candidate output allocation.
            const bool outputFailed = !backend.RenderEffects(faultInputs, rejected, &diagnostic);
            const auto outputFailure = backend.Stats();
            check("failed output transaction counts allocations and rollback without changing live output",
                  outputFailed && !rejected.shadowMaskTarget && glIsTexture(oldTexture) &&
                  outputFailure.outputAllocationAttempts == beforeOutput.outputAllocationAttempts + 1 &&
                  outputFailure.outputAllocations == beforeOutput.outputAllocations &&
                  outputFailure.textureUploadCalls == beforeOutput.textureUploadCalls + 3 &&
                  outputFailure.resourceAllocations == beforeOutput.resourceAllocations + (compute ? 3u : 4u) &&
                  outputFailure.releasedResources == beforeOutput.releasedResources + (compute ? 3u : 4u) &&
                  outputFailure.ownedOutputTextures == beforeOutput.ownedOutputTextures &&
                  (compute ? fault43.Width() : fault33.Width()) == 64);
            check("output retry performs a second allocation then commits once",
                  backend.RenderEffects(faultInputs, recovered, &diagnostic) &&
                  backend.Stats().outputAllocationAttempts == beforeOutput.outputAllocationAttempts + 2 &&
                  backend.Stats().outputAllocations == beforeOutput.outputAllocations + 1 &&
                  backend.Stats().textureUploadCalls == beforeOutput.textureUploadCalls + 6 &&
                  !glIsTexture(oldTexture));
            scene.meshes.front().modelTransform[3].x += 0.015625f;
            if (compute) fault43.InjectNextUploadFailureForTesting();
            else fault33.InjectNextUploadFailureForTesting();
            const auto beforeUpdate = backend.Stats();
            const bool updateFailed = !backend.RenderEffects(faultInputs, rejected, &diagnostic);
            const auto failedUpdate = backend.Stats();
            check("failed replacement preserves committed scene and live BLAS but records real instance work",
                  updateFailed && failedUpdate.sceneUploads == beforeUpdate.sceneUploads &&
                  failedUpdate.instanceUploads == beforeUpdate.instanceUploads &&
                  failedUpdate.residentBLAS == beforeUpdate.residentBLAS &&
                  failedUpdate.ownedOutputTextures == beforeUpdate.ownedOutputTextures &&
                  failedUpdate.instanceUploadAttempts == beforeUpdate.instanceUploadAttempts + 1 &&
                  failedUpdate.bufferUploadCalls == beforeUpdate.bufferUploadCalls + (compute ? 4u : 3u) &&
                  failedUpdate.resourceAllocations == beforeUpdate.resourceAllocations + (compute ? 4u : 6u) &&
                  failedUpdate.releasedResources == beforeUpdate.releasedResources + (compute ? 4u : 6u));
            check("replacement retry reuploads uncommitted revision then commits exactly once",
                  backend.RenderEffects(faultInputs, recovered, &diagnostic) &&
                  backend.Stats().instanceUploadAttempts == beforeUpdate.instanceUploadAttempts + 2 &&
                  backend.Stats().instanceUploads == beforeUpdate.instanceUploads + 1 &&
                  backend.Stats().blasUploads == beforeUpdate.blasUploads &&
                  backend.Stats().materialUploads == beforeUpdate.materialUploads);
            const auto committed = backend.Stats();
            check("unchanged committed scene adds no work after retry",
                  backend.RenderEffects(faultInputs, recovered, &diagnostic) &&
                  backend.Stats().sceneUploadAttempts == committed.sceneUploadAttempts &&
                  backend.Stats().bufferUploadCalls == committed.bufferUploadCalls);
            backend.Shutdown();
            check("real backend shutdown balances all created/deleted names",
                  backend.Stats().resourceAllocations == backend.Stats().releasedResources &&
                  backend.Stats().residentBLAS == 0 && backend.Stats().ownedOutputTextures == 0 &&
                  glGetError() == GL_NO_ERROR);
        }

        // New allocation, refresh, resize and rollback under complete hostile
        // unpack state. Removing any normalizing field or binding restore fails.
        {
            FOpenGLDevice viewportDevice(ContextGeneration());
            auto readTarget = FRenderTarget::TextureViewport(viewportDevice, 16, 16, ContextGeneration());
            auto drawTarget = FRenderTarget::TextureViewport(viewportDevice, 16, 16, ContextGeneration());
            auto bindSeparate = [&] {
                glBindFramebuffer(GL_READ_FRAMEBUFFER, readTarget.Identity());
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawTarget.Identity());
            };
            auto separatePreserved = [&] {
                GLint read = 0, draw = 0;
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
                return read == static_cast<GLint>(readTarget.Identity()) &&
                    draw == static_cast<GLint>(drawTarget.Identity());
            };
            bindSeparate();
            auto nested = FRenderTarget::TextureViewport(viewportDevice, 16, 16, ContextGeneration());
            check("target allocation preserves distinct READ=A DRAW=B", separatePreserved());
            bindSeparate();
            const bool began = nested.Begin(); nested.End();
            check("target Begin/End preserves distinct READ=A DRAW=B", began && separatePreserved());
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            {
                FHostileUploadFixture hostile;
                originalAtlasUpload = __glewTexImage3D;
                atlasUploadCalls = invalidAtlasUnpack = 0;
                __glewTexImage3D = ObserveAtlasUpload;
                bindSeparate();
                auto firstHostile = FRenderTarget::TextureViewport(viewportDevice, 32, 32, ContextGeneration());
                check("target first allocation normalizes full unpack and preserves READ/DRAW",
                      firstHostile.IsValid() && hostile.Preserved() && separatePreserved() && hostile.NoError());
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                UHardwareGBuffer uploadGBuffer;
                UHardwareRasterizer uploadRaster;
                FOpenGLDevice uploadLightingDevice(ContextGeneration());
                URasterLightingPass uploadLighting;
                check("upload lighting initializes", uploadLighting.Init(ContextGeneration(), uploadLightingDevice, &diagnostic));
                UGL33RayTracingBackend uploadRays;
                UGPUMeshCache uploadMeshes(adapter);
                Material textured = cubeMaterial;
                textured.texWidth = textured.texHeight = 2; textured.texChannels = 3;
                textured.texData.assign(12, 120);
                FRenderScene uploadScene = scene;
                uploadScene.meshes[0].materialOverride = resolved(textured);
                const char* uploadHDR = "task13_final_upload.tmp.hdr";
                {
                    std::ofstream hdr(uploadHDR, std::ios::binary);
                    hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
                    const unsigned char pixels[16] = {120,80,60,129,120,80,60,129,120,80,60,129,120,80,60,129};
                    hdr.write(reinterpret_cast<const char*>(pixels), sizeof(pixels));
                }
                uploadScene.environment.skyPath = uploadHDR;
                for (int width : {64, 96, 64}) {
                    hostile.Set(); bindSeparate();
                    const bool targetOkay = nested.Resize(width, 64, ContextGeneration());
                    check("target resize normalizes unpack and preserves independent bindings",
                          targetOkay && hostile.Preserved() && separatePreserved() && hostile.NoError());
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                    hostile.Set();
                    const bool gbOkay = uploadGBuffer.Resize(width, 64, ContextGeneration());
                    check("G-buffer allocation/resize accepts hostile unpack state", gbOkay && hostile.Preserved() && hostile.NoError());
                    hostile.Set();
                    uploadScene.environment.skyPath.clear();
                    uploadLighting.PrepareEnvironment(uploadScene, ContextGeneration(), &diagnostic);
                    uploadScene.environment.skyPath = uploadHDR;
                    const bool envOkay = uploadLighting.PrepareEnvironment(uploadScene, ContextGeneration(), &diagnostic);
                    check("HDRI upload/cache preserves caller unit 12 and full unpack state", envOkay && hostile.Preserved() && hostile.NoError());
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, uploadLighting.EnvironmentTexture());
                    float environmentPixels[12] = {};
                    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGB, GL_FLOAT, environmentPixels);
                    bool environmentExact = envOkay;
                    for (int pixel = 0; pixel < 4; ++pixel)
                        environmentExact &= std::fabs(environmentPixels[pixel * 3] - .9375f) < .002f &&
                            std::fabs(environmentPixels[pixel * 3 + 1] - .625f) < .002f &&
                            std::fabs(environmentPixels[pixel * 3 + 2] - .46875f) < .002f;
                    check("HDRI first/refresh content ignores hostile row/image/skip layout", environmentExact);
                    hostile.Set();
                    for (auto& channel : textured.texData) ++channel;
                    textured.MarkRuntimeDirty();
                    uploadMeshes.BeginFrame();
                    const bool geometryOkay = uploadRaster.RenderGeometry(uploadScene, quality, uploadMeshes,
                        uploadGBuffer, ContextGeneration(), &diagnostic);
                    check("material first upload/refresh preserves full unpack state", geometryOkay && hostile.Preserved() && hostile.NoError());
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, TestGBufferFramebuffer(uploadGBuffer));
                    glReadBuffer((GL_COLOR_ATTACHMENT0 + static_cast<unsigned>(EHardwareGBufferSemantic::BaseColorRoughness)));
                    float centerAlbedo[4] = {};
                    glReadPixels(width / 2, 32, 1, 1, GL_RGBA, GL_FLOAT, centerAlbedo);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
                    const float encoded = textured.texData[0] / 255.0f;
                    const float texel = encoded <= 0.04045f
                        ? encoded / 12.92f
                        : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
                    check("material first/refresh sampled texels ignore hostile row/skip layout",
                          geometryOkay && std::fabs(centerAlbedo[0] - textured.baseColor.x * texel) < .002f &&
                          std::fabs(centerAlbedo[1] - textured.baseColor.y * texel) < .002f);
                    hostile.Set();
                    auto uploadSceneColor = TestHDRTarget(uploadLightingDevice, width, uploadGBuffer.Height());
                    const bool litOkay = uploadSceneColor && TestRenderLighting(uploadLighting, uploadLightingDevice,
                        uploadScene, quality, uploadGBuffer, *uploadSceneColor, diagnostic);
                    check("lighting allocation/resize preserves caller unit 12 and unpack state", litOkay && hostile.Preserved() && hostile.NoError());
                    FRayEffectInputs uploadInputs = retryInputs;
                    uploadInputs.scene = &uploadScene; uploadInputs.gbuffer = &uploadGBuffer;
                    uploadInputs.width = width;
                    hostile.Set();
                    FRayEffectOutputs effects;
                    const bool rayOkay = uploadRays.RenderEffects(uploadInputs, effects, &diagnostic);
                    check("Compatible allocation/scene refresh/resize preserves full unpack state", rayOkay && hostile.Preserved() && hostile.NoError());
                }
                hostile.Set(); ++textured.texData[0]; textured.MarkRuntimeDirty();
                uploadRaster.InjectNextMaterialTextureUploadFailureForTesting(); uploadMeshes.BeginFrame();
                const bool materialFailed = !uploadRaster.RenderGeometry(uploadScene, quality, uploadMeshes,
                    uploadGBuffer, ContextGeneration(), &diagnostic);
                check("material rollback restores hostile state", materialFailed && hostile.Preserved() && hostile.NoError());
                uploadScene.environment.skyPath.clear();
                uploadLighting.PrepareEnvironment(uploadScene, ContextGeneration(), &diagnostic);
                uploadScene.environment.skyPath = uploadHDR;
                hostile.Set(); uploadLighting.InjectNextEnvironmentTextureUploadFailureForTesting();
                const bool envFailed = !uploadLighting.PrepareEnvironment(uploadScene, ContextGeneration(), &diagnostic);
                check("HDRI rollback restores hostile state and unit 12", envFailed && hostile.Preserved() && hostile.NoError());
                hostile.Set(); uploadRays.InjectNextUploadFailureForTesting();
                uploadScene.meshes[0].modelTransform[3].x += .125f;
                FRayEffectInputs failInputs = retryInputs; failInputs.scene = &uploadScene;
                FRayEffectOutputs failOutputs;
                const bool rayFailed = !uploadRays.RenderEffects(failInputs, failOutputs, &diagnostic);
                check("Compatible upload rollback restores complete hostile state", rayFailed && hostile.Preserved() && hostile.NoError());
                hostile.Set();
                GLint maxSize = 0; glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
                const bool invalidGB = !uploadGBuffer.Resize(maxSize + 1, 64, ContextGeneration());
                const bool invalidSceneColor = !TestHDRTarget(uploadLightingDevice, maxSize + 1, 64);
                check("G-buffer/SceneColor rejected allocation preserves hostile state", invalidGB && invalidSceneColor && hostile.Preserved() && hostile.NoError());
                bindSeparate();
                const bool invalidTarget = !nested.Resize(maxSize + 1, 64, ContextGeneration());
                check("target failed GL allocation restores unpack and separate READ/DRAW",
                      invalidTarget && hostile.Preserved() && separatePreserved());
                hostile.NoError(); // Expected GL_INVALID_VALUE from deliberately oversized storage.
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                std::remove(uploadHDR);
                __glewTexImage3D = originalAtlasUpload;
                check("real Compatible atlas uploads normalize every unpack field at GL boundary",
                      atlasUploadCalls >= 3 && invalidAtlasUnpack == 0);
                uploadRays.Shutdown(); uploadRaster.Shutdown(); uploadLighting.Shutdown();
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        {
            strictOriginalFramebufferStatus = __glewCheckFramebufferStatus;
            __glewCheckFramebufferStatus = StrictGL33FramebufferStatus;
            UGL33RayTracingBackend maskRays;
            for (unsigned mask = 0; mask < 8; ++mask) {
                FRayEffectInputs maskInputs = retryInputs;
                maskInputs.features.rayTracedShadows = (mask & 1) != 0;
                maskInputs.features.rayTracedGI = (mask & 2) != 0;
                maskInputs.features.rayTracedReflections = (mask & 4) != 0;
                FRayEffectOutputs maskOutputs;
                const bool maskOkay = maskRays.RenderEffects(maskInputs, maskOutputs, &diagnostic);
                check(("GL33 baseline read-buffer rule effect mask " + std::to_string(mask)).c_str(),
                      maskOkay && bool(maskOutputs.shadowMaskTarget) == bool(mask & 1) &&
                      bool(maskOutputs.globalIlluminationTarget) == bool(mask & 2) &&
                      bool(maskOutputs.opticalContributionTarget) == bool(mask & 4));
            }
            __glewCheckFramebufferStatus = strictOriginalFramebufferStatus;
        }

        FRenderScene sharedScene;
        sharedScene.meshes.push_back(cubeInstance);
        UGL33RayTracingBackend scaleRays;
        FRayEffectInputs scaleInputs;
        scaleInputs.gbuffer = &gbuffer;
        scaleInputs.scene = &sharedScene;
        scaleInputs.features.rayTracing = true;
        scaleInputs.features.rayTracedShadows = true;
        scaleInputs.quality = quality;
        scaleInputs.contextGeneration = ContextGeneration();
        // This is an upload/cache invariant probe. A single fragment keeps the
        // traversal bounded while the real GL backend still creates every TBO.
        scaleInputs.width = scaleInputs.height = 1;
        auto uploadScaleScene = [&]()
        {
            FRayEffectOutputs ignored;
            return scaleRays.RenderEffects(scaleInputs, ignored, &diagnostic);
        };
        bool scaleUploadsOK = uploadScaleScene();
        const std::uint64_t unchangedBLASUploads = scaleRays.Stats().blasUploads;
        const std::uint64_t unchangedInstanceUploads = scaleRays.Stats().instanceUploads;
        const std::uint64_t unchangedSceneUploads = scaleRays.Stats().sceneUploads;
        const bool unchangedUploadOK = uploadScaleScene();
        check("unchanged ray scene performs zero GL TBO uploads",
              unchangedUploadOK &&
              scaleRays.Stats().blasUploads == unchangedBLASUploads &&
              scaleRays.Stats().instanceUploads == unchangedInstanceUploads &&
              scaleRays.Stats().sceneUploads == unchangedSceneUploads);
        for (int count : {100, 1000})
        {
            sharedScene.meshes.resize(static_cast<std::size_t>(count), cubeInstance);
            for (int i = 0; i < count; ++i)
            {
                sharedScene.meshes[static_cast<std::size_t>(i)].objectIdentity =
                    static_cast<std::uint32_t>(i + 1);
                sharedScene.meshes[static_cast<std::size_t>(i)].modelTransform =
                    glm::translate(glm::mat4(1.0f), glm::vec3(float(i), 0.0f, -5.0f));
            }
            scaleUploadsOK = uploadScaleScene() && scaleUploadsOK;
        }
        check("1/100/1000 shared cubes upload one GL BLAS TBO set",
              scaleUploadsOK && scaleRays.Stats().blasUploads == 1u &&
              scaleRays.Stats().instanceUploads == 3u &&
              scaleRays.Stats().residentBLAS == 1u);
        const std::uint64_t blasUploadsBeforeTransform =
            scaleRays.Stats().blasUploads;
        const std::uint64_t instanceUploadsBeforeTransform =
            scaleRays.Stats().instanceUploads;
        sharedScene.meshes.front().modelTransform[3].y += 1.0f;
        const bool transformedUploadOK = uploadScaleScene();
        check("transform-only edit uploads instances but not GL BLAS TBOs",
              transformedUploadOK &&
              scaleRays.Stats().blasUploads == blasUploadsBeforeTransform &&
              scaleRays.Stats().instanceUploads == instanceUploadsBeforeTransform + 1u);
        const std::uint64_t blasUploadsBeforeRevision =
            scaleRays.Stats().blasUploads;
        cube->MarkGeometryDirty();
        const bool revisedUploadOK = uploadScaleScene();
        check("geometry revision uploads exactly one replacement GL BLAS TBO set",
              revisedUploadOK &&
              scaleRays.Stats().blasUploads == blasUploadsBeforeRevision + 1u &&
              scaleRays.Stats().residentBLAS == 1u);
        scaleRays.Shutdown();

        if (computeQualityAvailable)
        {
            FRenderScene computeSharedScene;
            computeSharedScene.meshes.push_back(cubeInstance);
            UGL43RayTracingBackend computeScaleRays;
            FRayEffectInputs computeScaleInputs = scaleInputs;
            computeScaleInputs.scene = &computeSharedScene;
            auto uploadComputeScaleScene = [&]()
            {
                FRayEffectOutputs ignored;
                return computeScaleRays.RenderEffects(
                    computeScaleInputs, ignored, &diagnostic);
            };
            bool computeScaleOK = uploadComputeScaleScene();
            const std::uint64_t computeUnchangedBLAS =
                computeScaleRays.Stats().blasUploads;
            const std::uint64_t computeUnchangedInstances =
                computeScaleRays.Stats().instanceUploads;
            const std::uint64_t computeUnchangedMaterials =
                computeScaleRays.Stats().materialUploads;
            const std::uint64_t computeUnchangedScenes =
                computeScaleRays.Stats().sceneUploads;
            computeScaleOK = uploadComputeScaleScene() && computeScaleOK;
            check("unchanged GL43 scene performs zero SSBO or atlas uploads",
                  computeScaleOK &&
                  computeScaleRays.Stats().blasUploads == computeUnchangedBLAS &&
                  computeScaleRays.Stats().instanceUploads ==
                      computeUnchangedInstances &&
                  computeScaleRays.Stats().materialUploads ==
                      computeUnchangedMaterials &&
                  computeScaleRays.Stats().sceneUploads ==
                      computeUnchangedScenes);
            for (int count : {100, 1000})
            {
                computeSharedScene.meshes.resize(
                    static_cast<std::size_t>(count), cubeInstance);
                for (int i = 0; i < count; ++i)
                {
                    computeSharedScene.meshes[static_cast<std::size_t>(i)]
                        .objectIdentity = static_cast<std::uint32_t>(i + 1);
                    computeSharedScene.meshes[static_cast<std::size_t>(i)]
                        .modelTransform = glm::translate(glm::mat4(1.0f),
                            glm::vec3(float(i), 0.0f, -5.0f));
                }
                computeScaleOK = uploadComputeScaleScene() && computeScaleOK;
            }
            check("GL43 1/100/1000 shared cubes keep one resident BLAS",
                  computeScaleOK &&
                  computeScaleRays.Stats().blasUploads == 1u &&
                  computeScaleRays.Stats().instanceUploads == 3u &&
                  computeScaleRays.Stats().residentBLAS == 1u);
            const std::uint64_t computeBLASBeforeTransform =
                computeScaleRays.Stats().blasUploads;
            const std::uint64_t computeInstancesBeforeTransform =
                computeScaleRays.Stats().instanceUploads;
            computeSharedScene.meshes.front().modelTransform[3].y += 0.75f;
            const bool computeTransformOK = uploadComputeScaleScene();
            check("GL43 transform-only edit uploads instances without BLAS",
                  computeTransformOK &&
                  computeScaleRays.Stats().blasUploads ==
                      computeBLASBeforeTransform &&
                  computeScaleRays.Stats().instanceUploads ==
                      computeInstancesBeforeTransform + 1u);
            const std::uint64_t computeBLASBeforeMaterial =
                computeScaleRays.Stats().blasUploads;
            const std::uint64_t computeMaterialsBeforeMaterial =
                computeScaleRays.Stats().materialUploads;
            computeSharedScene.meshes.front().materialOverride->ao += 0.01f;
            const bool computeMaterialOK = uploadComputeScaleScene();
            check("GL43 material-only edit uploads material data without BLAS",
                  computeMaterialOK &&
                  computeScaleRays.Stats().blasUploads ==
                      computeBLASBeforeMaterial &&
                  computeScaleRays.Stats().materialUploads ==
                      computeMaterialsBeforeMaterial + 1u);
            const std::uint64_t computeBLASBeforeGeometry =
                computeScaleRays.Stats().blasUploads;
            cube->MarkGeometryDirty();
            const bool computeGeometryOK = uploadComputeScaleScene();
            check("GL43 geometry revision replaces exactly one BLAS SSBO set",
                  computeGeometryOK &&
                  computeScaleRays.Stats().blasUploads ==
                      computeBLASBeforeGeometry + 1u &&
                  computeScaleRays.Stats().residentBLAS == 1u);
            FRenderScene emptyComputeScene;
            computeScaleInputs.scene = &emptyComputeScene;
            const bool computeWorldReplacementOK = uploadComputeScaleScene();
            check("GL43 world replacement releases unused resident BLAS",
                  computeWorldReplacementOK &&
                  computeScaleRays.Stats().residentBLAS == 0u);
            computeScaleRays.Shutdown();
        }

        FRaySceneCache cache;
        const std::uint64_t metadataBefore =
            cache.Stats().materialTextureMetadataEvaluations;
        const std::uint64_t bytesBefore = cache.Stats().materialTextureBytesScanned;
        const std::uint64_t beforeDirtyRevision =
            cache.Prepare(sharedScene).materialRevision;
        check("1000 shared ray instances inspect one unique material and zero texture bytes",
              cache.Stats().materialTextureMetadataEvaluations == metadataBefore + 1u &&
              cache.Stats().materialTextureBytesScanned == bytesBefore);
        cubeMaterial.MarkRuntimeDirty();
        const std::uint64_t afterDirtyRevision =
            cache.Prepare(sharedScene).materialRevision;
        check("same-path material runtime revision invalidates ray atlas metadata",
              afterDirtyRevision != beforeDirtyRevision &&
              cache.Stats().materialTextureBytesScanned == bytesBefore);
        FRenderScene replacement;
        cache.Prepare(replacement);
        check("world replacement releases unused BLAS",
              cache.Stats().residentBLAS == 0u && cache.Stats().blasReleases == 1u);

        FRayEffectInputs resizeInputs;
        resizeInputs.gbuffer = &gbuffer;
        resizeInputs.scene = &scene;
        resizeInputs.features.rayTracing = true;
        resizeInputs.features.rayTracedShadows = true;
        resizeInputs.features.rayTracedGI = resizeInputs.features.rayTracedReflections = false;
        resizeInputs.features.rayTracedTranslucency = false;
        resizeInputs.quality = quality;
        resizeInputs.contextGeneration = ContextGeneration();
        resizeInputs.width = resizeInputs.height = 64;
        FRayEffectOutputs resizeOutput;
        const bool first64 = rays.RenderEffects(resizeInputs, resizeOutput, &diagnostic);
        const std::uint64_t allocations64 = rays.Stats().outputAllocations;
        const bool same64 = rays.RenderEffects(resizeInputs, resizeOutput, &diagnostic);
        resizeInputs.width = 80; resizeInputs.height = 48;
        const bool wide = rays.RenderEffects(resizeInputs, resizeOutput, &diagnostic);
        resizeInputs.width = resizeInputs.height = 64;
        const bool back64 = rays.RenderEffects(resizeInputs, resizeOutput, &diagnostic);
        check("64->80x48->64 resize is bounded and idempotent", first64 && same64 &&
              wide && back64 && rays.Stats().outputAllocations == allocations64 + 2u &&
              rays.OwnedOutputTextureCount() == 1u);

        if (computeQualityAvailable)
        {
            UGL43RayTracingBackend computeResizeRays;
            FRayEffectOutputs computeResizeOutput;
            const bool computeFirst64 = computeResizeRays.RenderEffects(
                resizeInputs, computeResizeOutput, &diagnostic);
            const std::uint64_t computeAllocations64 =
                computeResizeRays.Stats().outputAllocations;
            const bool computeSame64 = computeResizeRays.RenderEffects(
                resizeInputs, computeResizeOutput, &diagnostic);
            resizeInputs.width = 80;
            resizeInputs.height = 48;
            const bool computeWide = computeResizeRays.RenderEffects(
                resizeInputs, computeResizeOutput, &diagnostic);
            resizeInputs.width = resizeInputs.height = 64;
            const bool computeBack64 = computeResizeRays.RenderEffects(
                resizeInputs, computeResizeOutput, &diagnostic);
            check("GL43 64->80x48->64 resize is bounded and idempotent",
                  computeFirst64 && computeSame64 && computeWide &&
                  computeBack64 &&
                  computeResizeRays.Stats().outputAllocations ==
                      computeAllocations64 + 2u &&
                  computeResizeRays.OwnedOutputTextureCount() == 1u);

            const std::uint64_t computeOriginalGeneration = ContextGeneration();
            const std::uint64_t computeNextGeneration =
                computeOriginalGeneration + 77u;
            const std::uint64_t computeAbandonedBefore =
                computeResizeRays.Stats().abandonedResources;
            SetActiveRenderTargetContextGeneration(computeNextGeneration);
            const bool computeRecreated = computeResizeRays.Init(
                computeNextGeneration, &diagnostic);
            check("GL43 context transition abandons stale names and recreates lazily",
                  computeRecreated &&
                  computeResizeRays.ContextGeneration() ==
                      computeNextGeneration &&
                  computeResizeRays.Stats().abandonedResources >
                      computeAbandonedBefore);
            const std::uint64_t computeReleasedBefore =
                computeResizeRays.Stats().releasedResources;
            computeResizeRays.Shutdown();
            check("GL43 same-generation shutdown deletes current names",
                  computeResizeRays.Stats().releasedResources >
                      computeReleasedBefore &&
                  computeResizeRays.ContextGeneration() == 0);
            SetActiveRenderTargetContextGeneration(computeOriginalGeneration);
        }

        const std::uint64_t originalGeneration = ContextGeneration();
        const std::uint64_t nextGeneration = originalGeneration + 101u;
        const std::uint64_t abandonedBefore = rays.Stats().abandonedResources;
        SetActiveRenderTargetContextGeneration(nextGeneration);
        const bool recreated = rays.Init(nextGeneration, &diagnostic);
        check("context transition abandons stale names and recreates lazily", recreated &&
              rays.ContextGeneration() == nextGeneration &&
              rays.Stats().abandonedResources > abandonedBefore);
        const std::uint64_t releasedBefore = rays.Stats().releasedResources;
        rays.Shutdown();
        check("same-generation shutdown deletes current names",
              rays.Stats().releasedResources > releasedBefore &&
              rays.ContextGeneration() == 0);
        SetActiveRenderTargetContextGeneration(originalGeneration);

        std::unique_ptr<UWorld> routedWorld = LoadRenderParityFixture();
        bool routedRayEffects = false;
        if (routedWorld)
        {
            ACamera& routedCamera = routedWorld->GetCamera();
            routedCamera.SetOrientation(routedCamera.yaw, routedCamera.pitch);
            routedCamera.SetFOV(routedCamera.fov, 1.0f);
            FSceneRenderer worldRenderer;
            worldRenderer.Init();
            FRenderTarget routedTarget = FRenderTarget::TextureViewport(
                *worldRenderer.Device(), 64, 64, ContextGeneration());
            FRenderFeatures routedFeatures = ResolveRenderFeatures(FRenderFeatures{}, 2, std::nullopt, routedWorld->GetScene().renderOverrides).features;
            routedFeatures.rayTracing = true;
            routedFeatures.rayTracedShadows = true;
            routedFeatures.rayTracedGI = true;
            routedFeatures.rayTracedReflections = true;
            FBackendSelection routedSelection;

            routedSelection.selected = ERayBackendKind::OpenGLCompatible;


            FRenderQuality routedQuality = quality;
            routedQuality.giSamples = 2;
            routedQuality.giBounces = 2;
            routedRayEffects = worldRenderer.Render(*routedWorld, routedCamera,
                routedTarget, routedFeatures, routedQuality, routedSelection,
                ContextGeneration()) &&
                worldRenderer.Stats().rayBackendCalls == 1u &&
                worldRenderer.Stats().rayDispatches == 0u &&
                worldRenderer.Stats().activeRayBackend ==
                    ERayBackendKind::OpenGLCompatible &&
                worldRenderer.Stats().rayResourceAllocations > 0u &&
                worldRenderer.Stats().cpuReadbacks == 0u;
            auto readTarget = [](const FRenderTarget& target) {
                GLint priorRead = 0, priorBuffer = GL_BACK;
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &priorRead);
                glGetIntegerv(GL_READ_BUFFER, &priorBuffer);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, target.Identity());
                glReadBuffer(GL_COLOR_ATTACHMENT0);
                std::vector<unsigned char> pixels(64u * 64u * 3u);
                glReadPixels(0, 0, 64, 64, GL_RGB, GL_UNSIGNED_BYTE,
                             pixels.data());
                glBindFramebuffer(GL_READ_FRAMEBUFFER,
                                  static_cast<GLuint>(priorRead));
                glReadBuffer(static_cast<GLenum>(priorBuffer));
                return pixels;
            };
            std::vector<std::vector<unsigned char>> temporalImages;
            if (routedRayEffects)
            {
                temporalImages.push_back(readTarget(routedTarget));
                for (int temporalFrame = 1; temporalFrame != 32; ++temporalFrame)
                {
                    routedRayEffects = routedRayEffects && worldRenderer.Render(
                        *routedWorld, routedCamera, routedTarget, routedFeatures,
                        routedQuality, routedSelection, ContextGeneration());
                    temporalImages.push_back(readTarget(routedTarget));
                }
            }
            double strongestEarlyVariance = 0.0;
            double matchingLateVariance = 0.0;
            if (temporalImages.size() == 32)
            {
                for (std::size_t channel = 0; channel < temporalImages[0].size();
                     ++channel)
                {
                    auto variance = [&](int begin) {
                        double mean = 0.0, square = 0.0;
                        for (int f = begin; f != begin + 8; ++f)
                        {
                            const double value = temporalImages[f][channel];
                            mean += value; square += value * value;
                        }
                        mean /= 8.0;
                        return square / 8.0 - mean * mean;
                    };
                    const double early = variance(0);
                    if (early > strongestEarlyVariance)
                    {
                        strongestEarlyVariance = early;
                        matchingLateVariance = variance(24);
                    }
                }
            }
            check("static stochastic pixel variance falls over 32 temporal frames",
                strongestEarlyVariance > 0.0 &&
                matchingLateVariance < strongestEarlyVariance);
            std::printf("visual-probe temporal-32 earlyVariance=%.6f lateVariance=%.6f\n",
                strongestEarlyVariance, matchingLateVariance);

            routedCamera.eye.x += 0.35f;
            const bool movedOK = worldRenderer.Render(*routedWorld, routedCamera,
                routedTarget, routedFeatures, routedQuality, routedSelection,
                ContextGeneration());
            const auto resetPixels = readTarget(routedTarget);
            FSceneRenderer freshRenderer;
            freshRenderer.Init();
            FRenderTarget freshTarget = FRenderTarget::TextureViewport(
                *freshRenderer.Device(), 64, 64, ContextGeneration());
            const bool freshOK = freshRenderer.Render(*routedWorld, routedCamera,
                freshTarget, routedFeatures, routedQuality, routedSelection,
                ContextGeneration());
            const auto freshPixels = readTarget(freshTarget);
            check("camera change resets frame index and leaves no old-color ghost",
                movedOK && freshOK && worldRenderer.Stats().temporalFrameIndex == 0 &&
                resetPixels == freshPixels);
            std::printf("visual-probe camera-reset frameIndex=%u exactFreshMatch=%d\n",
                worldRenderer.Stats().temporalFrameIndex,
                int(resetPixels == freshPixels));
            freshRenderer.Shutdown();
            freshTarget.Release();
            worldRenderer.Shutdown();
        }
        check("FSceneRenderer factory scheduler executes the real GL33 ray path",
              routedWorld != nullptr && routedRayEffects);

        if (computeQualityAvailable)
        {
            std::unique_ptr<UWorld> computeRoutedWorld =
                LoadRenderParityFixture();
            bool computeRoutedRayEffects = false;
            if (computeRoutedWorld)
            {
                ACamera& computeRoutedCamera = computeRoutedWorld->GetCamera();
                computeRoutedCamera.SetOrientation(
                    computeRoutedCamera.yaw, computeRoutedCamera.pitch);
                computeRoutedCamera.SetFOV(computeRoutedCamera.fov, 1.0f);
                FSceneRenderer computeWorldRenderer;
                computeWorldRenderer.Init();
                FRenderTarget computeRoutedTarget =
                    FRenderTarget::TextureViewport(
                        *computeWorldRenderer.Device(), 64, 64, ContextGeneration());
                FRenderFeatures computeRoutedFeatures =
                    ResolveRenderFeatures(FRenderFeatures{}, 2, std::nullopt, computeRoutedWorld->GetScene().renderOverrides).features;
                computeRoutedFeatures.rayTracing = true;
                computeRoutedFeatures.rayTracedShadows = true;
                computeRoutedFeatures.rayTracedGI = true;
                computeRoutedFeatures.rayTracedReflections = true;
                FBackendSelection computeRoutedSelection;

                computeRoutedSelection.selected =
                    ERayBackendKind::OpenGLCompute;


                FRenderQuality computeRoutedQuality = quality;
                computeRoutedQuality.giSamples = 2;
                computeRoutedQuality.giBounces = 2;
                FBackendSelection explicitCompatible = computeRoutedSelection;
                explicitCompatible.selected =
                    ERayBackendKind::OpenGLCompatible;
                const bool compatibleOK = computeWorldRenderer.Render(
                    *computeRoutedWorld, computeRoutedCamera,
                    computeRoutedTarget, computeRoutedFeatures,
                    computeRoutedQuality, explicitCompatible,
                    ContextGeneration());
                const bool renderOK = compatibleOK && computeWorldRenderer.Render(
                    *computeRoutedWorld, computeRoutedCamera,
                    computeRoutedTarget, computeRoutedFeatures,
                    computeRoutedQuality, computeRoutedSelection,
                    ContextGeneration());
                const FWorldRendererStats& routedStats =
                    computeWorldRenderer.Stats();
                computeRoutedRayEffects = renderOK &&
                    routedStats.rayBackendCalls == 2u &&
                    routedStats.rayDispatches == 1u &&
                    routedStats.rayMemoryBarriers == 1u &&
                    routedStats.activeRayBackend ==
                        ERayBackendKind::OpenGLCompute &&
                    routedStats.rayResourceAllocations > 0u &&
                    routedStats.cpuFramebufferGenerations == 0u &&
                    routedStats.cpuReadbacks == 0u &&
                    routedStats.cpuFramebufferUploads == 0u;
                computeWorldRenderer.Shutdown();
            }
            check("FSceneRenderer switches OpenGL test routes with zero CPU bridges",
                  computeRoutedWorld != nullptr && computeRoutedRayEffects);
        }

        {
            std::ofstream ppm(outputPath, std::ios::binary);
            ppm << "P6\n64 64\n255\n";
            for (int y = 63; y >= 0; --y)
                ppm.write(reinterpret_cast<const char*>(combined.second.data() + y * 64 * 3), 64 * 3);
            check("ray-effects PPM written", static_cast<bool>(ppm));
        }
        check("ray-effects pass leaves no GL error", glGetError() == GL_NO_ERROR);
        rays.Shutdown();
        lighting.Shutdown();
        gbuffer.Release();
        meshCache.Clear();
        std::printf("=== ray-effects gates: %d passed, %d failed ===\n", passed, failed);
        if (failed && !diagnostic.empty()) std::fprintf(stderr, "%s\n", diagnostic.c_str());
        return failed == 0 ? 0 : 1;
    }
};

static int RunRayEffectsGates(const std::string& outputPath)
{
    FRayEffectsSelfTestApp app;
    if (!app.Init(64, 64, "Ray Effects Self-Test")) return 2;
    return app.RunGates(outputPath);
}

class FDeprecatedRayTracerLifecycleSelfTestApp final : public Engine
{
public:
    int RunGates()
    {
        glfwHideWindow(window_);
        int passed = 0, failed = 0;
        auto check = [&](const char* label, bool result)
        {
            std::printf("[%s] %s\n", result ? "PASS" : "FAIL", label);
            result ? ++passed : ++failed;
        };
        auto allNonZero = [](const auto& identities)
        {
            return std::all_of(identities.begin(), identities.end(),
                [](unsigned identity) { return identity != 0; });
        };
        auto allZero = [](const auto& identities)
        {
            return std::all_of(identities.begin(), identities.end(),
                [](unsigned identity) { return identity == 0; });
        };

        std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(0.8f)));
        cube->material.baseColor = glm::vec3(0.75f, 0.2f, 0.1f);
        cube->material.texData = {255, 64, 32};
        cube->material.texWidth = 1;
        cube->material.texHeight = 1;
        cube->material.texChannels = 3;
        const glm::mat4 model = glm::translate(glm::mat4(1.0f),
                                               glm::vec3(0.0f, 0.0f, -5.0f));

        // Three black pixels lit along the view axis isolate the educational
        // Blinn peak. Specular .5 must recover its original 0.35 linear gain.
        {
            UHybridPass hybrid;
            hybrid.Init();
            hybrid.UploadSceneTriangles({{-1,-1,-2}, {1,-1,-2}, {0,1,-2}});
            UGBuffer gb;
            gb.Init(3, 1);
            Material material;
            for (int i = 0; i < 3; ++i) {
                material.specular = i * .5f;
                gb.TestAndSet(i, 0, .5f, glm::vec3(0), {0,0,1}, glm::vec3(0), ToPhong(material).ks);
            }
            hybrid.UploadGBuffer(gb);
            ACamera camera;
            camera.eye = {0,0,1};
            GLint viewport[4];
            glGetIntegerv(GL_VIEWPORT, viewport);
            glViewport(0, 0, 3, 1);
            glClear(GL_DEPTH_BUFFER_BIT);
            hybrid.Render(camera, camera.eye, glm::vec3(1), 3, 1);
            unsigned char rgba[12] = {};
            glReadPixels(0, 0, 3, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
            hybrid.Cleanup();
            bool matches = true;
            for (int i = 0; i < 3; ++i) {
                const float peak = .35f * i;
                const int expected = int(std::lround(255.f * std::pow(peak / (1.f + peak), 1.f / 2.2f)));
                matches &= std::abs(int(rgba[4*i]) - expected) <= 1;
            }
            std::printf("[Hybrid] Specular 0/.5/1 red=%d/%d/%d\n", rgba[0], rgba[4], rgba[8]);
            check("educational hybrid retains default highlight gain and varies with Specular", matches);
        }

        unsigned externalSky = 0;
        const unsigned char skyPixel[] = {64, 96, 160};
        glGenTextures(1, &externalSky);
        glBindTexture(GL_TEXTURE_2D, externalSky);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 1, 1, 0, GL_RGB,
                     GL_UNSIGNED_BYTE, skyPixel);
        glBindTexture(GL_TEXTURE_2D, 0);

        UMeshRayTracer rayTracer;
        rayTracer.Init();
        const auto firstInit = rayTracer.ResourceState();
        check("deprecated ray tracer initializes one program and quad",
              firstInit.program != 0 && firstInit.vertexArray != 0 &&
              firstInit.vertexBuffer != 0);
        rayTracer.Init();
        const auto duplicateInit = rayTracer.ResourceState();
        check("deprecated ray tracer Init is idempotent",
              duplicateInit.program == firstInit.program &&
              duplicateInit.vertexArray == firstInit.vertexArray &&
              duplicateInit.vertexBuffer == firstInit.vertexBuffer);

        rayTracer.SetSky(externalSky);
        rayTracer.UploadMesh(*cube, model);
        const auto uploaded = rayTracer.ResourceState();
        check("deprecated ray tracer owns a complete uploaded scene",
              uploaded.blasUploaded && uploaded.blasSignature != 0 &&
              uploaded.triangleCount == cube->triangleCount() &&
              uploaded.nodeCount > 0 && uploaded.instanceCount == 1 &&
              uploaded.textureLayers == 1 &&
              uploaded.cachedBLAS == 1 && uploaded.cachedMeshOffsets == 1 &&
              uploaded.cachedInstanceLayers == 1 &&
              allNonZero(uploaded.sceneBuffers) &&
              allNonZero(uploaded.sceneTextures) &&
              uploaded.skyTexture == externalSky);

        alignas(UMesh) unsigned char storage[sizeof(UMesh)];
        auto* reused = new (storage) UMesh();
        reused->vertices = cube->vertices; reused->indices = cube->indices; reused->FinalizeGeometry();
        rayTracer.UploadMesh(*reused, model);
        const auto firstAddress = rayTracer.ResourceState();
        reused->~UMesh();
        reused = new (storage) UMesh(); // Same address, distinct asset identity.
        reused->vertices = cube->vertices; reused->indices.assign(cube->indices.begin(), cube->indices.begin() + 3); reused->FinalizeGeometry();
        rayTracer.UploadMesh(*reused, model);
        const auto secondAddress = rayTracer.ResourceState();
        check("deprecated ray tracer rebuilds when a mesh address is reused",
              secondAddress.blasSignature != firstAddress.blasSignature && secondAddress.triangleCount == 1 && secondAddress.cachedBLAS == 1);
        reused->vertices[0].position.x += .25f; reused->FinalizeGeometry();
        rayTracer.UploadMesh(*reused, model);
        const auto revised = rayTracer.ResourceState();
        check("deprecated ray tracer rebuilds when mesh geometry changes",
              revised.blasSignature != secondAddress.blasSignature && revised.cachedBLAS == 1);
        reused->~UMesh();

        rayTracer.Cleanup();
        const auto cleaned = rayTracer.ResourceState();
        check("deprecated ray tracer Cleanup clears all ownership and cache state",
              cleaned.program == 0 && cleaned.vertexArray == 0 &&
              cleaned.vertexBuffer == 0 && allZero(cleaned.sceneBuffers) &&
              allZero(cleaned.sceneTextures) && cleaned.skyTexture == 0 &&
              !cleaned.blasUploaded && cleaned.blasSignature == 0 &&
              cleaned.triangleCount == 0 && cleaned.nodeCount == 0 &&
              cleaned.instanceCount == 0 && cleaned.textureLayers == 0 &&
              cleaned.cachedBLAS == 0 && cleaned.cachedMeshOffsets == 0 &&
              cleaned.cachedInstanceLayers == 0);
        check("deprecated ray tracer deletes owned GL objects but not external sky",
              glIsProgram(uploaded.program) == GL_FALSE &&
              glIsVertexArray(uploaded.vertexArray) == GL_FALSE &&
              glIsBuffer(uploaded.vertexBuffer) == GL_FALSE &&
              std::all_of(uploaded.sceneBuffers.begin(), uploaded.sceneBuffers.end(),
                  [](unsigned identity) { return glIsBuffer(identity) == GL_FALSE; }) &&
              std::all_of(uploaded.sceneTextures.begin(), uploaded.sceneTextures.end(),
                  [](unsigned identity) { return glIsTexture(identity) == GL_FALSE; }) &&
              glIsTexture(externalSky) == GL_TRUE);

        rayTracer.Cleanup();
        const auto cleanedAgain = rayTracer.ResourceState();
        check("deprecated ray tracer repeated Cleanup remains empty",
              cleanedAgain.program == 0 &&
              allZero(cleanedAgain.sceneBuffers) &&
              allZero(cleanedAgain.sceneTextures) &&
              !cleanedAgain.blasUploaded && cleanedAgain.cachedBLAS == 0);

        rayTracer.Init();
        rayTracer.SetSky(externalSky);
        rayTracer.UploadMesh(*cube, model);
        const auto reuploaded = rayTracer.ResourceState();
        const bool completeReupload =
              reuploaded.program != 0 && reuploaded.blasUploaded &&
              reuploaded.triangleCount == cube->triangleCount() &&
              allNonZero(reuploaded.sceneBuffers) &&
              allNonZero(reuploaded.sceneTextures);
        check("same-scene reinit recreates every uploaded GL resource",
              completeReupload);
        if (completeReupload)
        {
            ACamera camera;
            glViewport(0, 0, 16, 16);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            rayTracer.RenderFrame(camera, 16, 16);
            check("same-scene RenderFrame succeeds after Shutdown-style reuse",
                  glGetError() == GL_NO_ERROR);
        }
        else
        {
            check("same-scene RenderFrame succeeds after Shutdown-style reuse",
                  false);
        }

        rayTracer.Cleanup();
        glDeleteTextures(1, &externalSky);
        check("deprecated ray tracer lifecycle leaves no GL error",
              glGetError() == GL_NO_ERROR);

        UWorld world;
        auto* actor = new AActor();
        auto* component = new UMeshComponent();
        component->mesh = cube.get();
        actor->SetMesh(component);
        actor->SetActorLocation(glm::vec3(0.0f, 0.0f, -5.0f));
        world.Spawn(actor);
        FRenderTarget target = FRenderTarget::DefaultFramebuffer(
            16, 16, ContextGeneration());
        FRenderFeatures features;
        FRenderQuality quality;
        quality.giSamples = 0;
        FBackendSelection backend;

        {
            std::unique_ptr<IDeprecatedWorldRenderExecutor> software =
                CreateDeprecatedWorldRenderExecutor(
                    ELegacyRendererOverride::SoftwareRasterizer);
            IDeprecatedWorldRenderExecutor* observed = software.get();
            FSceneRenderer routed(std::move(software));
            routed.Init();
            routed.Init();
            const bool firstRender = routed.Render(
                world, world.GetCamera(), target, features, quality, backend,
                ContextGeneration(), nullptr, 3);
            check("software override maps exactly and renders once per route",
                  observed->OverrideKind() ==
                      ELegacyRendererOverride::SoftwareRasterizer &&
                  firstRender &&
                  observed->LifecycleStats().initializations == 1 &&
                  observed->LifecycleStats().executions == 1);
            routed.Shutdown();
            routed.Shutdown();
            check("software override Shutdown is idempotent",
                  observed->LifecycleStats().shutdowns == 1);
            routed.Init();
            const bool reusedRender = routed.Render(
                world, world.GetCamera(), target, features, quality, backend,
                ContextGeneration(), nullptr, 3);
            check("software override is reusable without double execution",
                  reusedRender &&
                  observed->LifecycleStats().initializations == 2 &&
                  observed->LifecycleStats().executions == 2 &&
                  observed->LifecycleStats().shutdowns == 1);
            routed.Shutdown();
            check("software override closes its second lifecycle once",
                  observed->LifecycleStats().shutdowns == 2);
        }

        {
            std::unique_ptr<IDeprecatedWorldRenderExecutor> pureGPU =
                CreateDeprecatedWorldRenderExecutor(
                    ELegacyRendererOverride::PureGPURayTracer);
            IDeprecatedWorldRenderExecutor* observed = pureGPU.get();
            FSceneRenderer routed(std::move(pureGPU));
            routed.Init();
            routed.Init();
            const bool firstRender = routed.Render(
                world, world.GetCamera(), target, features, quality, backend,
                ContextGeneration());
            check("pure GPU override maps exactly and renders once per route",
                  observed->OverrideKind() ==
                      ELegacyRendererOverride::PureGPURayTracer &&
                  firstRender &&
                  observed->LifecycleStats().initializations == 1 &&
                  observed->LifecycleStats().executions == 1);
            routed.Shutdown();
            routed.Shutdown();
            check("pure GPU override Shutdown is idempotent",
                  observed->LifecycleStats().shutdowns == 1);
            routed.Init();
            const bool reusedRender = routed.Render(
                world, world.GetCamera(), target, features, quality, backend,
                ContextGeneration());
            check("pure GPU override reuploads the same scene exactly once",
                  reusedRender &&
                  observed->LifecycleStats().initializations == 2 &&
                  observed->LifecycleStats().executions == 2 &&
                  observed->LifecycleStats().shutdowns == 1);
            routed.Shutdown();
            check("pure GPU override closes its second lifecycle once",
                  observed->LifecycleStats().shutdowns == 2);
        }

        check("deprecated override routing leaves no GL error",
              glGetError() == GL_NO_ERROR);
        std::printf("=== deprecated ray tracer lifecycle gates: %d passed, %d failed ===\n",
                    passed, failed);
        const int legacyFailures = failed;
        passed = 0; failed = 0;
        int developerWarnings = 0;
        int normalCalls = 0;
        FSceneRenderer normalRenderer;
        normalRenderer.Init();
        FDeveloperOverrideController developer(CreateDeveloperWorldRenderRoute,
            [&](const std::string&) { ++developerWarnings; });
        auto statsEqual = [&](ELegacyRendererOverride kind, std::uint64_t attempts,
                              std::uint64_t initialized, std::uint64_t executed, std::uint64_t stopped) {
            const auto stats=developer.Stats(kind);
            return stats.initializationAttempts==attempts && stats.initializations==initialized &&
                stats.executions==executed && stats.shutdowns==stopped;
        };
        const auto cpuKind=ELegacyRendererOverride::SoftwareRasterizer;
        const auto gpuKind=ELegacyRendererOverride::PureGPURayTracer;
        FDeveloperRenderFrame frame{&world, &world.GetCamera(), &target,
            &features, &quality, &backend, ContextGeneration()};
        auto renderDeveloper = [&] { return developer.Render(frame, [&] {
            ++normalCalls;
            return normalRenderer.Render(world, world.GetCamera(), target, features,
                quality, backend, ContextGeneration());
        }); };
        check("Developer None exclusively renders normal hardware",
            developer.Apply(ELegacyRendererOverride::None) && renderDeveloper() &&
            normalCalls == 1 && developerWarnings == 0 && statsEqual(cpuKind,0,0,0,0) && statsEqual(gpuKind,0,0,0,0));
        check("Developer CPU factory renders through shared world renderer",
            developer.Apply(ELegacyRendererOverride::SoftwareRasterizer) &&
            renderDeveloper() && normalCalls == 1 && developerWarnings == 1 && statsEqual(cpuKind,1,1,1,0) &&
            normalRenderer.Stats().hardwareGBufferPasses==1);
        check("Developer same CPU override is a no-op",
            developer.Apply(ELegacyRendererOverride::SoftwareRasterizer) &&
            renderDeveloper() && normalCalls == 1 && developerWarnings == 1 && statsEqual(cpuKind,1,1,2,0) &&
            normalRenderer.Stats().hardwareGBufferPasses==1);
        check("Developer switches to real pure GPU factory exclusively",
            developer.Apply(ELegacyRendererOverride::PureGPURayTracer) &&
            renderDeveloper() && normalCalls == 1 && developerWarnings == 2 && statsEqual(cpuKind,1,1,2,1) &&
            statsEqual(gpuKind,1,1,1,0) && normalRenderer.Stats().hardwareGBufferPasses==1);
        check("Developer returning to None resumes hardware once",
            developer.Apply(ELegacyRendererOverride::None) && renderDeveloper() &&
            normalCalls == 2 && normalRenderer.Stats().hardwareGBufferPasses == 2 && statsEqual(gpuKind,1,1,1,1));
        check("Developer repeated CPU activation renders without repeated warning",
            developer.Apply(ELegacyRendererOverride::SoftwareRasterizer) &&
            renderDeveloper() && developerWarnings == 2 && normalCalls == 2 && statsEqual(cpuKind,2,2,3,1) &&
            normalRenderer.Stats().hardwareGBufferPasses==2);
        const std::string worldOutput = FWorldSerializer::Save(world);
        check("active Developer override never leaks into serialized world",
            !worldOutput.empty() && worldOutput.find("LegacyOverride") == std::string::npos &&
            worldOutput.find("ShowDeprecatedFeatures") == std::string::npos &&
            worldOutput.find("ShowExperimentalWarnings") == std::string::npos);
        developer.Shutdown(); developer.Shutdown();
        check("Developer actual route shutdown totals are idempotent",
            statsEqual(cpuKind,2,2,3,2) && statsEqual(gpuKind,1,1,1,1));

        std::vector<std::string> failureWarnings;
        FDeveloperOverrideController initFailure(CreateDeveloperWorldRenderRoute,
            [&](const std::string& message) { failureWarnings.push_back(message); });
        bool failedActivation=true;
        {
            FScopedRejectedDeveloperLink reject;
            failedActivation=initFailure.Apply(gpuKind);
        }
        const auto failedStats=initFailure.Stats(gpuKind);
        check("real link failure rejects override and deletes partially initialized program",
            !failedActivation && developerRejectedProgram!=0 && !glIsProgram(developerRejectedProgram) &&
            developerRejectedShaders[0]!=0 && developerRejectedShaders[1]!=0 &&
            !glIsShader(developerRejectedShaders[0]) && !glIsShader(developerRejectedShaders[1]) &&
            initFailure.ActiveOverride()==ELegacyRendererOverride::None && failedStats.initializationAttempts==1 &&
            failedStats.initializations==0 && failedStats.executions==0 && failedStats.shutdowns==1);
        check("real failed activation emits diagnostic without consuming deprecated warning",
            failureWarnings.size()==1 && failureWarnings[0].find("activation failed")!=std::string::npos &&
            failureWarnings[0].find(" | Deprecated ")==std::string::npos);
        int recoveredHardware=0;
        auto recoverNormal=[&] { ++recoveredHardware; return normalRenderer.Render(world,world.GetCamera(),target,
            features,quality,backend,ContextGeneration()); };
        check("real init failure restores one normal hardware frame",
            initFailure.Render(frame,recoverNormal) && recoveredHardware==1);
        check("real failed GPU route can retry initialization and execute exactly once",
            initFailure.Apply(gpuKind) && initFailure.Render(frame,recoverNormal) && recoveredHardware==1 &&
            initFailure.Stats(gpuKind).initializationAttempts==2 && initFailure.Stats(gpuKind).initializations==1 &&
            initFailure.Stats(gpuKind).executions==1 && initFailure.Stats(gpuKind).shutdowns==1 &&
            failureWarnings.size()==2 && failureWarnings[1].find(" | Deprecated ")!=std::string::npos);
        FDeveloperRenderFrame invalidFrame=frame;
        invalidFrame.contextGeneration=ContextGeneration()+1;
        check("real failed frame disables GPU route without another execution or hardware pass",
            !initFailure.Render(invalidFrame,recoverNormal) && recoveredHardware==1 &&
            initFailure.ActiveOverride()==ELegacyRendererOverride::None &&
            initFailure.Stats(gpuKind).executions==1 && initFailure.Stats(gpuKind).shutdowns==2);
        check("real frame after disabled broken route returns to hardware",
            initFailure.Render(frame,recoverNormal) && recoveredHardware==2);
        initFailure.Shutdown();
        check("real failed-init/retry lifecycles each clean up exactly once", initFailure.Stats(gpuKind).shutdowns==2);
        normalRenderer.Shutdown();
        check("Developer route shutdown leaves no GL error", glGetError() == GL_NO_ERROR);
        std::printf("=== Developer Settings real-GL routing: %d passed, %d failed ===\n", passed, failed);
        failed += legacyFailures;
        return failed == 0 ? 0 : 1;
    }
};

static int RunDeprecatedRayTracerLifecycleGates()
{
    FDeprecatedRayTracerLifecycleSelfTestApp app;
    if (!app.Init(16, 16, "Deprecated Ray Tracer Lifecycle Self-Test")) return 2;
    return app.RunGates();
}

class FComputeInitSelfTestApp final : public Engine
{
public:
    int RunGate()
    {
        glfwHideWindow(window_);
        if (!GraphicsCapabilities().SupportsComputeBackend())
        {
            std::printf("[SKIP] OpenGL 4.3 Compute/SSBO unavailable\n");
            return 0;
        }
        UGL43RayTracingBackend backend;
        std::string diagnostic;
        const bool initialized = backend.Init(ContextGeneration(), &diagnostic);
        std::printf("[%s] GL43 compute backend initialization%s%s\n",
            initialized ? "PASS" : "FAIL",
            diagnostic.empty() ? "" : ": ", diagnostic.c_str());
        backend.Shutdown();
        UWorld world;
        world.GetCamera().SetFOV(60, 1);
        auto mesh = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
        auto* actor = new AActor; auto* component = new UMeshComponent;
        component->mesh = mesh.get(); actor->SetMesh(component);
        actor->SetActorLocation(glm::vec3(0, 0, -5)); world.Spawn(actor);
        FSceneRenderer renderer;
        auto target = FRenderTarget::DefaultFramebuffer(8, 8, ContextGeneration());
        FRenderFeatures features; features.rayTracing = true;
        FRenderQuality quality;
        const auto selection = SelectRayBackend(ERHIBackend::OpenGL, GraphicsCapabilities());
        const bool rendered = renderer.Render(world, world.GetCamera(), target, features, quality, selection, ContextGeneration());
        const auto stats = renderer.Stats();
        const bool implicitRay = rendered && stats.rayBackendInitializations > 0 && stats.rayBackendCalls > 0;
        std::printf("[%s] first default-target render without Init initializes and invokes ray backend\n", implicitRay ? "PASS" : "FAIL");
        renderer.Shutdown();
        return initialized && implicitRay ? 0 : 1;
    }
};

static int RunComputeInitGate()
{
    FComputeInitSelfTestApp app;
    if (!app.Init(8, 8, "Compute Init Self-Test")) return 2;
    return app.RunGate();
}

// Structural performance contract: no timing thresholds and no frame readback.
class FRenderPerformanceSelfTestApp final : public Engine
{
public:
    int RunGates()
    {
        glfwHideWindow(window_);
        int passed = 0, failed = 0;
        auto check = [&](bool condition, const char* name) {
            std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", name);
            condition ? ++passed : ++failed;
        };
        {
            const auto generation=ContextGeneration();
            auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            FRHIMeshUploadAdapter adapter; UGPUMeshCache cache(adapter); UHardwareRasterizer rasterizer; UHardwareGBuffer gbuffer;
            FRenderScene scene; FRenderMeshInstance instance; instance.mesh=mesh.get();
            instance.modelTransform=glm::translate(glm::mat4(1),glm::vec3(0,0,-5)); scene.meshes.push_back(instance);
            std::string error;
            const bool rendered=gbuffer.Resize(32,32,generation) && rasterizer.RenderGeometry(scene,cache,gbuffer,generation,&error);
            const bool detached=cache.GetDevice()==nullptr;
            const GLuint vertex=rendered ? mesh->RenderData()->vertexBuffer->NativeHandle() : 0;
            const GLuint index=rendered ? mesh->RenderData()->indexBuffer->NativeHandle() : 0;
            cache.Clear();
            check(rendered && detached && cache.Stats().releases==1 && cache.Stats().abandons==0 &&
                !glIsBuffer(vertex) && !glIsBuffer(index), "detached owned-device clear counts actual buffer deletion as release");
            gbuffer.Release(); rasterizer.Shutdown();
        }
        {
            const auto generation=ContextGeneration();
            auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            FOpenGLDevice device(generation); FRHIMeshUploadAdapter adapter; adapter.SetDevice(&device); UGPUMeshCache cache(adapter);
            cache.Acquire(*mesh,generation);
            const GLuint vertex=mesh->RenderData()->vertexBuffer->NativeHandle();
            const GLuint index=mesh->RenderData()->indexBuffer->NativeHandle();
            SetActiveRenderTargetContextGeneration(generation+100);
            cache.Clear();
            const bool abandoned=cache.Stats().abandons==1 && cache.Stats().releases==0 && glIsBuffer(vertex) && glIsBuffer(index);
            SetActiveRenderTargetContextGeneration(generation);
            glDeleteBuffers(1,&vertex); glDeleteBuffers(1,&index);
            check(abandoned,"generation change before cache shutdown counts surviving old buffers as abandon");
        }
        {
            const auto generation=ContextGeneration();
            UWorld world; world.GetCamera().SetFOV(60,1);
            auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            auto* actor=new AActor; auto* component=new UMeshComponent; component->mesh=mesh.get(); actor->SetMesh(component);
            actor->SetActorLocation(glm::vec3(0,0,-5)); world.Spawn(actor);
            FSceneRenderer renderer; renderer.Init(); FRenderFeatures features; FRenderQuality quality;
            const auto selection=SelectRayBackend(ERHIBackend::OpenGL, GraphicsCapabilities());
            FRenderTarget first=FRenderTarget::TextureViewport(*renderer.Device(),32,32,generation);
            const bool deferred=renderer.Render(world,world.GetCamera(),first,features,quality,selection,generation,nullptr,2);
            const auto deferredStats=renderer.Stats();
            const bool forward=renderer.Render(world,world.GetCamera(),first,features,quality,selection,generation,nullptr,0);
            const auto forwardStats=renderer.Stats();
            check(deferred && deferredStats.liveGBufferTextures==9 && forward && forwardStats.liveGBufferTextures==0 &&
                forwardStats.liveGBufferFramebuffers==0,"forward transition clears borrowed G-buffer live stats");
            const bool deferredAgain=renderer.Render(world,world.GetCamera(),first,features,quality,selection,generation,nullptr,2);
            features.rayTracing=true;
            const bool rayReady=renderer.Render(world,world.GetCamera(),first,features,quality,selection,generation,nullptr,2);
            const auto rayStats=renderer.Stats();
            check(rayReady && rayStats.liveReconstructionTextures==8 && rayStats.rayBackendCalls>0,
                "context generation transition starts with live ray reconstruction resources");
            SetActiveRenderTargetContextGeneration(generation+100);
            FOpenGLDevice nextDevice(generation+100);
            FRenderTarget next=FRenderTarget::TextureViewport(nextDevice,32,32,generation+100);
            const bool changed=renderer.Render(world,world.GetCamera(),next,features,quality,selection,generation+100,nullptr,0);
            const auto changedStats=renderer.Stats();
            check(deferredAgain && changed && changedStats.liveGBufferTextures==0 && changedStats.liveGBufferFramebuffers==0 &&
                changedStats.liveReconstructionTextures==0,
                "generation transition to forward releases reconstruction before replacing the device");
            renderer.Shutdown();
            const auto shutdownStats=renderer.Stats();
            check(shutdownStats.liveGBufferTextures==0 && shutdownStats.liveGBufferFramebuffers==0,
                "shutdown after generation transition keeps G-buffer live stats at zero");
            next.Release(); SetActiveRenderTargetContextGeneration(generation); first.Release();
        }
        for (int count : {1, 100, 1000})
        {
            std::printf("--- performance scene: %d shared cubes ---\n", count);
            std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(0.03f)));
            cube->material.texWidth = cube->material.texHeight = 1;
            cube->material.texChannels = 3;
            cube->material.texData = {180, 120, 80};
            UWorld world;
            const char* environmentPath = "task13_performance.tmp.hdr";
            {
                std::ofstream hdr(environmentPath, std::ios::binary);
                hdr << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n";
                const unsigned char pixel[4] = {160, 100, 80, 129};
                hdr.write(reinterpret_cast<const char*>(pixel), sizeof(pixel));
            }
            world.GetScene().skyHDRI = environmentPath;
            world.GetCamera().eye = glm::vec3(0);
            world.GetCamera().SetOrientation(0, 0);
            world.GetCamera().SetFOV(60, 1);
            for (int i = 0; i < count; ++i)
            {
                auto* actor = new AActor(); auto* component = new UMeshComponent();
                component->mesh = cube.get(); actor->SetMesh(component);
                actor->SetActorLocation(glm::vec3((float(i % 32) - 15.5f) * .09f,
                    (float(i / 32) - 15.5f) * .09f, -5));
                world.Spawn(actor);
            }
            FSceneRenderer renderer; renderer.Init();
            FRenderTarget target = FRenderTarget::TextureViewport(*renderer.Device(), 64, 64, ContextGeneration());
            FRenderFeatures features;
            FRenderQuality quality; quality.giSamples = 1; quality.giBounces = 1;
            auto selection = SelectRayBackend(ERHIBackend::OpenGL, GraphicsCapabilities());
            auto render = [&]() {
                const auto before = renderer.Stats();
                const bool ok = renderer.Render(world, world.GetCamera(), target,
                    features, quality, selection, ContextGeneration());
                const auto after = renderer.Stats();
                check(ok && after.hardwareDrawCalls - before.hardwareDrawCalls == 1 &&
                    after.instancesDrawn - before.instancesDrawn == std::uint64_t(count) &&
                    after.instanceBufferUploads - before.instanceBufferUploads == 2,
                    "shared cubes batch into one indexed draw with two per-pass instance uploads");
                check(after.cpuFramebufferGenerations == 0 && after.cpuReadbacks == 0 &&
                    after.cpuFramebufferUploads == 0, "normal frame has zero CPU bridge work");
                return after;
            };
            for (int frame = 0; frame != 4; ++frame)
            {
                if (frame == 2) world.GetScene().Actors[0]->SetActorLocation(glm::vec3(0, 0, -5));
                if (frame == 3) { cube->vertices[0].position.x += .001f; cube->MarkGeometryDirty(); }
                const auto stats = render();
                check(stats.geometryUploads == 1 && stats.geometryReuploads == (frame == 3 ? 1u : 0u) &&
                    stats.residentGeometryResources == 1, "shared geometry uploads 1/0/0/one revision only");
                check(stats.rayFactoryCalls == 0 && stats.rayBackendInitializations == 0 &&
                    stats.rayBackendCalls == 0 && stats.rayResourceAllocations == 0 &&
                    stats.raySceneUploads == 0 && stats.rayDraws == 0 && stats.rayDispatches == 0 &&
                    stats.rayMemoryBarriers == 0 && stats.rayReleasedResources == 0 &&
                    stats.raySceneUploadAttempts == 0 && stats.rayBLASUploadAttempts == 0 &&
                    stats.rayInstanceUploadAttempts == 0 && stats.rayMaterialUploadAttempts == 0 &&
                    stats.rayOutputAllocationAttempts == 0 && stats.rayBufferUploadCalls == 0 &&
                    stats.rayTextureUploadCalls == 0 && stats.liveRayOutputTextures == 0 && stats.liveRayBLAS == 0,
                    "RT-off real route performs zero factory/init/allocation/upload/draw/dispatch/barrier work");
            }
            if(count==1) {
                bool offFrames=true;
                for(int frame=0;frame<120;++frame)
                    offFrames=renderer.Render(world,world.GetCamera(),target,features,quality,selection,ContextGeneration()) && offFrames;
                auto* map=renderer.Device()->GlobalShaderMap();
                const auto off=renderer.Stats();
                check(offFrames && map && !map->IsCompiled(FRayAccumulateShader::StaticType()) &&
                    !map->IsCompiled(FRayFilterShader::StaticType()) && !map->IsComputeCompiled("RayEffects") && !map->IsComputeCompiled("RayEffects", 1) && off.reconstructionResourceAllocations==0 &&
                    off.rayFactoryCalls==0 && off.rayDispatches==0,
                    "120 RT-off frames do not compile reconstruction shaders or create ray resources");
            }
            std::vector<ERayBackendKind> testBackends{ERayBackendKind::OpenGLCompatible};
            if (selection.selected == ERayBackendKind::OpenGLCompute) testBackends.push_back(selection.selected);
            for (auto expected : testBackends)
            {
                features.rayTracing = true;
                selection = {expected, {}};
                const auto before = renderer.Stats();
                const auto first = render();
                check(first.activeRayBackend == expected && !first.backendReason.empty(),
                    "OpenGL test routes report the active backend and reason");
                std::printf("backend=%s reason=%s draws=%llu dispatches=%llu barriers=%llu\n",
                    RayBackendName(first.activeRayBackend),
                    first.backendReason.c_str(), first.rayDraws, first.rayDispatches, first.rayMemoryBarriers);
                check(first.rayDispatches - before.rayDispatches == (expected == ERayBackendKind::OpenGLCompute ? 1u : 0u) &&
                    first.rayMemoryBarriers - before.rayMemoryBarriers == (expected == ERayBackendKind::OpenGLCompute ? 1u : 0u),
                    "only compute backend dispatches and issues visibility barrier");
                check(first.rayDraws - before.rayDraws == (expected == ERayBackendKind::OpenGLCompatible ? 1u : 0u),
                    "fragment backend draws; compute backend does not report a draw");
                if (count == 1 && expected == ERayBackendKind::OpenGLCompatible)
                {
                    const auto warm = renderer.Stats();
                    const std::uint64_t targetIdentity = target.ResourceIdentity();
                    const std::uint64_t targetRevision = target.ResourceRevision();
                    const std::uint64_t targetAllocations = target.ResourceAllocations();
                    const std::uint64_t targetReleases = target.ReleasedResources();
                    bool unchangedFrames = true;
                    for (int stableFrame = 0; stableFrame != 100; ++stableFrame)
                        unchangedFrames = unchangedFrames && renderer.Render(
                            world, world.GetCamera(), target, features, quality,
                            selection, ContextGeneration());
                    const auto converged = renderer.Stats();
                    check(unchangedFrames &&
                        converged.rayResourceAllocations ==
                            warm.rayResourceAllocations &&
                        converged.primaryResourceAllocations == warm.primaryResourceAllocations &&
                        converged.primaryReleasedResources == warm.primaryReleasedResources &&
                        converged.primaryResourceIdentity == warm.primaryResourceIdentity &&
                        converged.materialTextureUploads == warm.materialTextureUploads &&
                        converged.geometryUploads == warm.geometryUploads &&
                        converged.geometryReuploads == warm.geometryReuploads &&
                        converged.gbufferResourceRevision == warm.gbufferResourceRevision &&
                        converged.environmentTextureUploads == warm.environmentTextureUploads &&
                        converged.presentationResourceAllocations == warm.presentationResourceAllocations &&
                        converged.presentationReleasedResources == warm.presentationReleasedResources &&
                        converged.presentationResourceRevision == warm.presentationResourceRevision &&
                        converged.presentationResourceIdentity == warm.presentationResourceIdentity &&
                        converged.rayBufferUploadCalls ==
                            warm.rayBufferUploadCalls &&
                        converged.rayTextureUploadCalls ==
                            warm.rayTextureUploadCalls &&
                        converged.reconstructionResourceAllocations ==
                            warm.reconstructionResourceAllocations &&
                        converged.reconstructionReleasedResources ==
                            warm.reconstructionReleasedResources &&
                        target.ResourceIdentity() == targetIdentity &&
                        target.ResourceRevision() == targetRevision &&
                        target.ResourceAllocations() == targetAllocations &&
                        target.ReleasedResources() == targetReleases &&
                        converged.liveReconstructionTextures == 8 &&
                        converged.liveReconstructionFramebuffers == 0,
                        "100 unchanged frames have zero allocation/upload/delete/recreate churn across every renderer and target resource");
                    check(converged.temporalFrameIndex >= 100,
                        "unchanged stochastic frames advance the exposed temporal sequence");
                }
                for (int cycle = 0; cycle != 3; ++cycle)
                {
                    world.BeginPlay();
                    for (int width : {64, 96, 64})
                    {
                        check(target.Resize(width, 64, ContextGeneration()), "viewport resize succeeds");
                        world.GetCamera().SetFOV(60, float(width) / 64.0f);
                        const auto stable = render();
                        check(stable.geometryUploads == 1 && stable.geometryReuploads == 1 &&
                            stable.residentGeometryResources == 1 && stable.liveGBufferTextures == 9 &&
                            stable.liveGBufferFramebuffers == 1 && stable.liveMaterialTextures == 1 &&
                            stable.liveHybridHDRTextures == 1 && stable.liveHybridFramebuffers == 1 &&
                            stable.liveEnvironmentTextures == 1 &&
                            stable.liveRayOutputTextures == 3 && stable.liveRayBLAS == 1 &&
                            stable.liveReconstructionTextures == 8 &&
                            stable.liveReconstructionFramebuffers == 0 &&
                            target.OwnedAttachmentCount() == 3,
                            "Play/resize live mesh/G-buffer/material/ray/target ownership remains bounded");
                        check(stable.rayBLASUploads == first.rayBLASUploads,
                            "unchanged scene and target resize never upload shared BLAS again");
                    }
                    world.EndPlay();
                }
            }
            // A synthetic ineligible selection exercises the production renderer
            // planner without substituting its hardware executor or ray backend.
            selection = {ERayBackendKind::None, "Injected unavailable ray backend"};
            const auto beforeDisabled = renderer.Stats();
            const auto disabled = render();
            check(disabled.backendReason == selection.fallbackReason &&
                disabled.activeRayBackend == ERayBackendKind::None &&
                disabled.rayBackendCalls == beforeDisabled.rayBackendCalls,
                "ineligible backend preserves raster primary and meaningful disable reason");
            features.rayTracing = false;
            selection = SelectRayBackend(ERHIBackend::OpenGL, GraphicsCapabilities());
            const auto beforeOff = renderer.Stats();
            const auto off = render();
            check(off.rayFactoryCalls == beforeOff.rayFactoryCalls &&
                off.rayResourceAllocations == beforeOff.rayResourceAllocations &&
                off.rayReleasedResources == beforeOff.rayReleasedResources &&
                off.raySceneUploadAttempts == beforeOff.raySceneUploadAttempts &&
                off.rayBLASUploadAttempts == beforeOff.rayBLASUploadAttempts &&
                off.rayInstanceUploadAttempts == beforeOff.rayInstanceUploadAttempts &&
                off.rayMaterialUploadAttempts == beforeOff.rayMaterialUploadAttempts &&
                off.rayOutputAllocationAttempts == beforeOff.rayOutputAllocationAttempts &&
                off.rayBufferUploadCalls == beforeOff.rayBufferUploadCalls &&
                off.rayTextureUploadCalls == beforeOff.rayTextureUploadCalls &&
                off.raySceneUploads == beforeOff.raySceneUploads && off.rayDraws == beforeOff.rayDraws &&
                off.rayDispatches == beforeOff.rayDispatches && off.rayMemoryBarriers == beforeOff.rayMemoryBarriers,
                "RT-on to RT-off adds zero ray work even with cached backend");
            const auto lifetime = renderer.Stats();
            renderer.Shutdown(); target.Release();
            const auto closed = renderer.Stats();
            check(closed.rayResourceAllocations == closed.rayReleasedResources,
                "renderer aggregates every ray allocation and rollback/shutdown release");
            check(closed.reconstructionResourceAllocations ==
                    closed.reconstructionReleasedResources,
                "renderer releases every reconstruction allocation");
            check(closed.residentGeometryResources == 0 && closed.liveGBufferTextures == 0 &&
                closed.liveGBufferFramebuffers == 0 && closed.liveMaterialTextures == 0 &&
                closed.liveHybridHDRTextures == 0 && closed.liveHybridFramebuffers == 0 &&
                closed.liveEnvironmentTextures == 0 && closed.liveRayOutputTextures == 0 &&
                closed.liveRayBLAS == 0 && closed.liveReconstructionTextures == 0 &&
                closed.liveReconstructionFramebuffers == 0 &&
                target.OwnedAttachmentCount() == 0,
                "shutdown releases all owned resource classes");
            renderer.Init();
            target = FRenderTarget::TextureViewport(*renderer.Device(), 64, 64, ContextGeneration());
            const auto restarted = render();
            check(restarted.geometryUploads == lifetime.geometryUploads + 1 &&
                restarted.rayResourceAllocations == lifetime.rayResourceAllocations,
                "renderer restart preserves cumulative totals and RT-off remains lazy");
            renderer.Shutdown(); target.Release();
            std::remove(environmentPath);
            check(glGetError() == GL_NO_ERROR, "performance scene ends without GL errors");
        }
        {
            auto cube=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            UWorld world; FScene scene; world.SetRenderScene(&scene);
            world.GetCamera().SetOrientation(0,0); world.GetCamera().SetFOV(60,1);
            auto* actor=new AActor; auto* component=new UMeshComponent; component->mesh=cube.get(); actor->SetMesh(component);
            actor->SetActorLocation({0,0,-5}); world.Spawn(actor); world.SendAllEndOfFrameUpdates();
            FSceneRenderer renderer; renderer.Init();
            FRenderTarget target=FRenderTarget::TextureViewport(*renderer.Device(),64,64,ContextGeneration());
            FRenderFeatures features; FRenderQuality quality;
            auto backend=SelectRayBackend(ERHIBackend::OpenGL, GraphicsCapabilities());
            auto render = [&] { world.SendAllEndOfFrameUpdates(); return renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration()); };
            const bool first=render(); auto before=renderer.Stats().drawCommandRebuilds;
            const bool still=render(); const auto stationary=renderer.Stats().drawCommandRebuilds-before; before=renderer.Stats().drawCommandRebuilds;
            actor->SetActorLocation({.1f,0,-5}); const bool moved=render(); const auto transformed=renderer.Stats().drawCommandRebuilds-before; before=renderer.Stats().drawCommandRebuilds;
            component->hasMaterialOverride=true; component->materialOverride.baseColor={.3f,.5f,.7f}; component->MarkRenderStateDirty();
            const bool changed=render(); const auto material=renderer.Stats().drawCommandRebuilds-before;
            check(first && still && moved && changed && stationary==0 && transformed==0 && material==1,
                "persistent scene command rebuilds are 0 for still and moved, 1 for material change");
            before=renderer.Stats().drawCommandRebuilds;
            cube->vertices[0].position.x += .001f; cube->MarkGeometryDirty();
            const bool revised=render();
            check(revised && renderer.Stats().drawCommandRebuilds-before==1,
                "persistent scene rebuilds commands after geometry revision");
            renderer.Shutdown(); target.Release(); world.SetRenderScene(nullptr);
        }
        {
            auto cube=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            UWorld world; world.GetCamera().SetOrientation(0,0); world.GetCamera().SetFOV(60,1);
            auto* actor=new AActor; auto* component=new UMeshComponent; component->mesh=cube.get(); actor->SetMesh(component);
            component->hasMaterialOverride = true;
            component->materialOverride.baseColor = glm::vec3(0.65f, 0.08f, 0.12f);


            actor->SetActorLocation({0,0,-5}); world.Spawn(actor);
            auto* light=new ALight(new PointLightComponent(glm::vec3(1),glm::vec3(10)));
            light->SetActorLocation({-2,2,-3}); world.Spawn(light);
            FSceneRenderer renderer; renderer.Init();
            FRenderTarget target=FRenderTarget::TextureViewport(*renderer.Device(),64,64,ContextGeneration());
            FRenderFeatures features; FRenderQuality quality; quality.shadowMapResolution=512; quality.temporalFrames=1;
            const auto backend=SelectRayBackend(ERHIBackend::OpenGL, GraphicsCapabilities());
            const bool shadowed=renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            const auto first=renderer.Stats();
            std::uint64_t pointCulled = 0;
            for (const auto count : first.pointShadowCulledDrawsByFace) pointCulled += count;
            check(pointCulled == first.shadowCulledDraws && first.sunShadowCulledDraws == 0,
                "point shadow culled counts are reported per face");
            check(shadowed && first.shadowDrawCalls>0 && first.shadowDrawCalls<6 &&
                first.shadowDrawCalls + first.shadowCulledDraws == 6 && first.hardwareDrawCalls==1 && first.geometryUploads==1 &&
                first.instanceBufferUploads==3,
                "point shadow cube culls outside faces without changing BasePass or upload counts");
            const auto pointShadowCalls = first.shadowDrawCalls;
            const auto rasterPixel = TestReadHDRPixel(*target.ColorResource(), 32, 32);
            features.rayTracing = true;
            features.rayTracedShadows = true;
            features.rayTracedGI = true;
            features.rayTracedReflections = true;
            const bool ray=renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            const auto healthy=renderer.Stats();
            const bool compute=backend.selected==ERayBackendKind::OpenGLCompute;
            check(ray && healthy.shadowDrawCalls==first.shadowDrawCalls && healthy.shadowCulledDraws==0 &&
                (compute ? healthy.rayDispatches>first.rayDispatches : healthy.rayDraws>first.rayDraws),
                "healthy ray shadows skip point shadow draws");

            // The ray cache validates all instances, including ones without raster draw commands.
            // An empty mesh rejects this frame after backend initialization and before dispatch.
            UMesh invalidMesh;
            FSceneRenderFrameInputs inputs;
            inputs.target=&target; inputs.features=features; inputs.quality=quality; inputs.backendSelection=backend;
            auto failing=renderer.BuildFrame(world,world.GetCamera(),inputs);
            failing.scene.meshes.emplace_back().mesh=&invalidMesh;
            failing.result=std::make_shared<bool>(false);
            renderer.RenderFrame_RenderThread(nullptr,failing);
            const auto failedFrame=renderer.Stats();
            check(*failing.result && failedFrame.rayBackendCalls==healthy.rayBackendCalls+1 &&
                failedFrame.backendReason.find("has no vertices")!=std::string::npos &&
                failedFrame.shadowDrawCalls==healthy.shadowDrawCalls+pointShadowCalls && failedFrame.geometryUploads==healthy.geometryUploads &&
                failedFrame.presentPasses==healthy.presentPasses+1 &&
                TestReadHDRPixel(*target.ColorResource(), 32, 32) == rasterPixel,
                "ray render failure restores raster shadows and ambient in the same frame");
            const bool retry=renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            const auto recovered=renderer.Stats();
            check(retry && recovered.shadowDrawCalls==failedFrame.shadowDrawCalls &&
                (compute ? recovered.rayDispatches>failedFrame.rayDispatches : recovered.rayDraws>failedFrame.rayDraws),
                "successful ray retry skips fallback on the next frame");

            auto reflectionOnly = features;
            reflectionOnly.rayTracedShadows = false;
            reflectionOnly.rayTracedGI = false;
            const bool reflected = renderer.Render(world, world.GetCamera(), target, reflectionOnly,
                                                   quality, backend, ContextGeneration());
            const auto reflectionPixel = TestReadHDRPixel(*target.ColorResource(), 32, 32);
            const auto beforeReconstructionFailure = renderer.Stats();
            renderer.InjectNextRayReconstructionFailureForTesting();
            const bool presented = renderer.Render(world, world.GetCamera(), target, features,
                                                   quality, backend, ContextGeneration());
            const auto failedReconstruction = renderer.Stats();
            check(reflected && presented && reflectionPixel != rasterPixel &&
                TestReadHDRPixel(*target.ColorResource(), 32, 32) == reflectionPixel &&
                failedReconstruction.shadowDrawCalls == beforeReconstructionFailure.shadowDrawCalls + pointShadowCalls &&
                failedReconstruction.rayBackendCalls == beforeReconstructionFailure.rayBackendCalls + 1 &&
                failedReconstruction.reconstructionPasses == beforeReconstructionFailure.reconstructionPasses &&
                failedReconstruction.presentPasses == beforeReconstructionFailure.presentPasses + 1,
                "reconstruction failure keeps reflections with same-frame ambient and raster shadows");

            const FBackendSelection incompatible{ERayBackendKind::Vulkan, {}};
            const bool initFailed=renderer.Render(world,world.GetCamera(),target,features,quality,incompatible,ContextGeneration());
            const auto latched=renderer.Stats();
            check(initFailed && latched.shadowDrawCalls==failedReconstruction.shadowDrawCalls+pointShadowCalls &&
                latched.rayFactoryCalls>failedReconstruction.rayFactoryCalls && latched.rayBackendCalls==failedReconstruction.rayBackendCalls,
                "ray initialization failure falls back on its first frame");
            const bool repeated=renderer.Render(world,world.GetCamera(),target,features,quality,incompatible,ContextGeneration());
            check(repeated && renderer.Stats().shadowDrawCalls==latched.shadowDrawCalls+pointShadowCalls &&
                renderer.Stats().rayFactoryCalls==latched.rayFactoryCalls,
                "latched ray failure retains shadows without retrying initialization");
            features.rayTracing=false;
            const auto beforeDisabled=renderer.Stats();
            const bool disabledFrame=renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            check(disabledFrame && renderer.Stats().shadowDrawCalls==beforeDisabled.shadowDrawCalls+pointShadowCalls &&
                renderer.Stats().rayBackendCalls==beforeDisabled.rayBackendCalls,
                "RT master off keeps point shadow fallback");
            features.rayTracing=true;
            const FBackendSelection unavailable;
            const auto beforeUnavailable=renderer.Stats();
            const bool unavailableFrame=renderer.Render(world,world.GetCamera(),target,features,quality,unavailable,ContextGeneration());
            check(unavailableFrame && renderer.Stats().shadowDrawCalls==beforeUnavailable.shadowDrawCalls+pointShadowCalls &&
                renderer.Stats().rayBackendCalls==beforeUnavailable.rayBackendCalls,
                "unavailable RT selection keeps point shadow fallback");
            features.rayTracing = false;
            auto* pointComponent = static_cast<PointLightComponent*>(light->lightComp);
            pointComponent->AttenuationRadius = 0.1f;
            const auto beforeRadius = renderer.Stats();
            const bool outsideLight = renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            const auto outsideStats = renderer.Stats();
            check(outsideLight && outsideStats.shadowDrawCalls == beforeRadius.shadowDrawCalls &&
                outsideStats.shadowCulledDraws == 6 &&
                outsideStats.hardwareDrawCalls == beforeRadius.hardwareDrawCalls + 1,
                "point radius culls shadow caster on every face but retains object");
            pointComponent->AttenuationRadius = 0.f;
            component->bCastShadow = false;
            const auto beforeNoShadow = renderer.Stats();
            const bool noShadowFrame = renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            const auto noShadow = renderer.Stats();
            check(noShadowFrame && noShadow.shadowDrawCalls == beforeNoShadow.shadowDrawCalls &&
                noShadow.shadowCulledDraws == 6 &&
                noShadow.hardwareDrawCalls == beforeNoShadow.hardwareDrawCalls + 1,
                "disabled cast shadow removes six face submissions but keeps object");
            component->bCastShadow = true; component->MaxDrawDistance = .1f;
            auto* receiverActor = new AActor; auto* receiver = new UMeshComponent;
            receiver->mesh = cube.get(); receiver->bCastShadow = false;
            receiverActor->SetMesh(receiver); receiverActor->SetActorLocation({0,0,-5}); world.Spawn(receiverActor);
            const auto beforeDistance = renderer.Stats();
            const bool distanceFrame = renderer.Render(world,world.GetCamera(),target,features,quality,backend,ContextGeneration());
            const auto distanceStats = renderer.Stats();
            const auto rayScene = ExtractRenderScene(world, world.GetCamera());
            check(distanceFrame && distanceStats.shadowDrawCalls == beforeDistance.shadowDrawCalls &&
                distanceStats.shadowCulledDraws == 12 && distanceStats.hardwareDrawCalls == beforeDistance.hardwareDrawCalls + 1 &&
                rayScene.meshes.size() == 2 && rayScene.visibleMeshIndices.size() == 1,
                "distance culls point-shadow caster and preserves ray instance");
            renderer.Shutdown(); target.Release();
        }
        std::printf("=== render performance gates: %d passed, %d failed ===\n", passed, failed);
        return failed ? 1 : 0;
    }
};

class FBoundedEditorRenderApp final : public EditorEngine
{
public:
    int CheckFrames(bool rayTracing, int ssaa)
    {
        glfwHideWindow(window_);
        proj_.defaultRenderFeatures.rayTracing = rayTracing;
        // The editor intentionally starts empty without a DefaultWorld. Supply
        // a serialized fixture through the real startup route in the gate's
        // temporary project, including this case's RT setting.
        {
            UWorld fixture;
            fixture.GetScene().renderOverrides.rayTracing = rayTracing;
            auto* actor = new AActor();
            auto* component = new UMeshComponent();
            component->meshRef = "Cube 0.5 0.5 0.5";
            actor->SetMesh(component);
            actor->SetActorLocation(glm::vec3(0, 0, -5));
            fixture.Spawn(actor);
            std::filesystem::create_directories("Setting");
            std::ofstream startup("Setting/DefaultEngine.ini");
            startup << "[Startup]\nDefaultWorld = RenderPerformanceFixture\n";
            startup.close();
            if (!startup || !FWorldSerializer::SaveToFile(
                    fixture, "Content/RenderPerformanceFixture.world"))
            {
                std::printf("[FAIL] prepare production Editor startup world\n");
                return 1;
            }
        }
        OnStartup();
        for (int frame = 0; frame != 3; ++frame)
        {
            glfwPollEvents();
            Tick(1.0f / 60.0f);
        }
        const auto stats = RendererStats();
        const auto outsideUI = ViewportCallsOutsideUI(), insideUI = ViewportCallsInsideUI();
        OnShutdown();
        const bool ok = outsideUI > 0 && insideUI == 0 && stats.hardwareDrawCalls > 0 && stats.presentPasses > 0 &&
            stats.outputWidth > 0 && stats.outputHeight > 0 &&
            stats.internalWidth == stats.outputWidth * ssaa &&
            stats.internalHeight == stats.outputHeight * ssaa &&
            stats.cpuFramebufferGenerations == 0 && stats.cpuFramebufferUploads == 0 && stats.cpuReadbacks == 0 &&
            (rayTracing ? stats.rayBackendCalls > 0 : stats.rayFactoryCalls == 0);
        std::printf("[%s] production Editor Render -> FEditorViewportClient -> FSceneRenderer RT=%d SSAA=%d output=%dx%d internal=%dx%d frames=%llu\n",
            ok ? "PASS" : "FAIL", int(rayTracing), ssaa, stats.outputWidth,
            stats.outputHeight, stats.internalWidth, stats.internalHeight,
            stats.presentPasses);
        std::printf("[Editor viewport calls] outside UI=%llu inside UI=%llu\n", outsideUI, insideUI);
        return ok ? 0 : 1;
    }
};

class FBoundedGameRenderApp final : public GameEngine
{
public:
    FBoundedGameRenderApp() : GameEngine("") {}
    int CheckFrames(bool rayTracing, int ssaa)
    {
        glfwHideWindow(window_);
        OnStartup();
        std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(.5f)));
        world_ = new UWorld();
        auto* actor = new AActor(); auto* component = new UMeshComponent();
        component->mesh = cube.get(); actor->SetMesh(component);
        actor->SetActorLocation(glm::vec3(0, 0, -5)); world_->Spawn(actor);
        world_->GetScene().renderOverrides.rayTracing = rayTracing;
        AttachRenderScene(world_);
        world_->BeginPlay();
        for (int frame = 0; frame != 3; ++frame) { world_->SendAllEndOfFrameUpdates(); Render(); }
        world_->EndPlay();
        const auto stats = RendererStats();
        OnShutdown();
        DetachRenderScene();
        delete world_; world_ = nullptr;
        const bool ok = stats.hardwareDrawCalls == 3 && stats.presentPasses == 3 &&
            stats.outputWidth == Width() && stats.outputHeight == Height() &&
            stats.internalWidth == Width() * ssaa &&
            stats.internalHeight == Height() * ssaa &&
            stats.cpuFramebufferGenerations == 0 && stats.cpuFramebufferUploads == 0 && stats.cpuReadbacks == 0 &&
            (rayTracing ? stats.rayBackendCalls == 3 : stats.rayFactoryCalls == 0);
        std::printf("[%s] production Game Render -> FGameViewportClient -> FSceneRenderer RT=%d SSAA=%d output=%dx%d internal=%dx%d frames=%llu\n",
            ok ? "PASS" : "FAIL", int(rayTracing), ssaa, stats.outputWidth,
            stats.outputHeight, stats.internalWidth, stats.internalHeight,
            stats.presentPasses);
        return ok ? 0 : 1;
    }
};

static int RunRenderPerformanceGates()
{
    int failed = 0;
    {
        FRenderPerformanceSelfTestApp app;
        if (!app.Init(64, 64, "Render Performance Self-Test")) return 2;
        failed += app.RunGates();
    }
    // Isolate startup settings, generated local Developer Settings and content
    // from the user's editor. No interactive loop, configuration mutation, or
    // renderer test hooks are needed; subclasses expose only existing hooks.
    const auto prior = std::filesystem::current_path();
    const auto temporary = std::filesystem::temp_directory_path() /
        ("render-role-gates-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(temporary / "Content");
    std::filesystem::create_directories(temporary / "Config");
    std::filesystem::current_path(temporary);
    for (int ssaa : {1, 2})
    for (bool rayTracing : {false, true})
    {
        {
            std::ofstream editorSettings("Config/EditorSettings.ini");
            editorSettings << "[Editor]\nSSAA = " << ssaa
                << "\n[Game]\nSSAA = " << ssaa << "\n";
            std::ofstream gameSettings("Config/GameSettings.ini");
            gameSettings << "[Render]\nSSAA = " << ssaa << "\n";
        }
        {
            FBoundedEditorRenderApp editor;
            if (!editor.Init(640, 480, "Bounded Editor Route")) { ++failed; continue; }
            failed += editor.CheckFrames(rayTracing, ssaa);
        }
        {
            FBoundedGameRenderApp game;
            if (!game.Init(64, 64, "Bounded Game Route")) { ++failed; continue; }
            failed += game.CheckFrames(rayTracing, ssaa);
        }
    }
    std::filesystem::current_path(prior);
    std::filesystem::remove_all(temporary);
    return failed ? 1 : 0;
}

struct FEditorDeletionTestAccess {
    static void FilterWidget(EditorEngine& e, FInputSnapshot& in) { e.FilterWidgetInput(in); }
    static void FocusViewport(EditorEngine& e) { ImGui::FocusWindow(e.viewportImageWindow_); }
    static void TestPlayWindowArguments() {
        assert(MakePlayWindowArguments("Content/my world.world", false, true) == "--game \"Content/my world.world\" --rhi=gl --demo-hud");
        assert(MakePlayWindowArguments("Content/world.world", true, false) == "--game \"Content/world.world\" --rhi=vulkan");
    }
    static void StartDemoPIE(EditorEngine& e) { TestPlayWindowArguments(); e.demoHUDEnabled_=true; e.BeginPIE(); }
    static std::shared_ptr<UCanvasPanel> DemoRoot(EditorEngine& e) { return std::dynamic_pointer_cast<UCanvasPanel>(e.demoHUDRoot_); }
    static bool IsPlaying(const EditorEngine& e) { return e.playing_; }

    static void PrepareComparison(EditorEngine& editor) {
        ImGui::GetIO().IniFilename=nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
        editor.resetLayout_=true; editor.comparisonMode_=true;
        for (int i=0;i<100;++i) {
            const std::string name="Cube"+std::to_string(i);
            AActor* cube=editor.AddActor("Cube",name.c_str());
            cube->SetActorLocation({(i%10-4.5f)*.25f,(i/10-4.5f)*.25f,-6.f});
            cube->SetActorScale({.09f,.09f,.09f});
        }
        AActor* light=editor.AddActor("Light","KeyLight"); light->SetActorLocation({-2,3,-3});
        light=editor.AddActor("Light","FillLight"); light->SetActorLocation({2,1,-4});
        editor.selected_=0; editor.camEye_={0,0,0}; editor.camYaw_=0; editor.camPitch_=0;
        editor.editorWorld_->GetScene().renderOverrides.rayTracing=false;
    }
    static void SetComparisonProjection(EditorEngine& editor, int mode) {
        editor.viewportProjection_=mode; editor.orthoCenter_={0,0,-6}; editor.orthoHeight_=4.f;
    }
    static bool PickComparisonActor(EditorEngine& editor) {
        const ACamera& cam=editor.renderedCamera_;
        const glm::vec3 point=editor.editorWorld_->GetScene().Actors[0]->GetActorLocation()-cam.eye;
        const float x=(glm::dot(point,cam.u)-cam.l)/(cam.r-cam.l);
        const float y=(glm::dot(point,cam.v)-cam.b)/(cam.t-cam.b);
        return editor.PickActorAt(cam,int(x*editor.viewportWidth_),int(y*editor.viewportHeight_),editor.viewportWidth_,editor.viewportHeight_);
    }
    static void PrepareLandscapeCapture(EditorEngine& editor) {
        editor.SetEditorWorld(new UWorld(), "LandscapeCapture");
        auto* actor=editor.AddActor("Landscape","Landscape"); actor->SetActorLocation({-3.5f,0.f,-3.5f});
        auto* landscape=dynamic_cast<ULandscapeComponent*>(actor->mesh); landscape->SelectedX=3; landscape->SelectedZ=3; landscape->SetHeight(3,3,5.f);
        auto* light=editor.AddActor("Light","KeyLight"); light->SetActorLocation({-2,6,2});
        editor.selected_=0; editor.camEye_={0,7,9}; editor.camYaw_=0; editor.camPitch_=-35;
        editor.editorWorld_->GetScene().renderOverrides.rayTracing=false;
    }
    static glm::vec2 LandscapePoint(EditorEngine& editor,int point) {
        auto* terrain=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh); glm::vec2 result;
        if(!terrain || !EditorEngine::ProjectLandscapePoint(*terrain,editor.renderedCamera_,point,
             {editor.viewportImageX_,editor.viewportImageY_},{float(editor.viewportWidth_),float(editor.viewportHeight_)},result))
            throw std::runtime_error("landscape control point is outside the viewport");
        return result;
    }
    static void EnableInput(EditorEngine& editor) { editor.comparisonMode_=false; }
    static bool LandscapeDragging(const EditorEngine& editor) { return editor.landscapeDrag_!=nullptr; }
    static float LandscapeCorner(const EditorEngine& editor) { return static_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh)->Heights[0]; }
    static int ViewportHeight(const EditorEngine& editor) { return editor.viewportHeight_; }
    static void ComparisonRect(const EditorEngine& editor, int& x,int& y,int& w,int& h) {
        x=static_cast<int>(editor.viewportImageX_); y=static_cast<int>(editor.viewportImageY_);
        w=editor.viewportWidth_; h=editor.viewportHeight_;
    }
    static void PrepareGridComparison(EditorEngine& editor) {
        editor.SetEditorWorld(new UWorld(), "GridOcclusion");
        AActor* cube = editor.AddActor("Cube", "Grid occluder");
        cube->SetActorLocation({0.7f, 1.2f, -3.0f});
        cube->SetActorRotation({0.0f, 12.0f, 0.0f});
        cube->SetActorScale({1.3f, 1.2f, 1.3f});
        cube->mesh->hasMaterialOverride = true;
        cube->mesh->materialOverride.baseColor = {0.34f, 0.13f, 0.05f};
        cube->mesh->materialOverride.emissive = {0.08f, 0.035f, 0.018f};
        cube->mesh->MarkRenderStateDirty();
        editor.selected_ = -1;
        editor.camEye_ = {-3.0f, 4.0f, 6.0f};
        editor.camYaw_ = 22.0f;
        editor.camPitch_ = -24.0f;
        editor.editorWorld_->GetScene().renderOverrides.rayTracing = false;
    }
    static void ConfigureGridComparison(EditorEngine& editor, ERenderShadingModel model, bool showGrid) {
        editor.editorWorld_->GetScene().renderOverrides.shadingModel = static_cast<int>(model);
        editor.showViewportGrid_ = showGrid;
    }
    static void ResizeComparisonPanel(EditorEngine& editor, float width) {
        editor.comparisonDockLeftWidth_=width; editor.resetLayout_=true;
    }
    static void ReleaseComparisonTarget(EditorEngine& editor) { editor.viewportTarget_.Release(); }
    static void Prepare(EditorEngine& editor) {
        AActor* cube = editor.AddActor("Cube", "RenderThreadCube");
        cube->SetActorLocation({0, 0, -5});
        cube->mesh->meshRef = "Cube 0.5 0.5 0.5";
        cube->mesh->mesh = UMesh::Resolve(cube->mesh->meshRef);
        FlushRenderingCommands();
        cube->mesh->mesh->material.baseColor = {0.7f, 0.7f, 0.7f};
        cube->mesh->mesh->material.MarkRuntimeDirty();
        cube->mesh->hasMaterialOverride = false;
        cube->mesh->MarkRenderStateDirty();
        AActor* light = editor.AddActor("Light", "RenderThreadLight");
        light->SetActorLocation({-2, 3, -3});
        editor.camEye_ = {0, 0, 0}; editor.camYaw_ = 0; editor.camPitch_ = 0;
    }
    static void Play(EditorEngine& editor) { editor.OnPlay(); }
    static void Stop(EditorEngine& editor) { editor.OnStop(); }
    static UWorld* PIE(EditorEngine& editor) { return editor.pieWorld_; }
    static UMeshComponent* Cube(EditorEngine& editor) { return editor.ActiveWorld().GetScene().Actors[0]->mesh; }
    static const FRenderTarget& Target(const EditorEngine& editor) { return editor.viewportTarget_; }
    static unsigned CloseUI(EditorEngine& editor) {
        const auto texture = static_cast<unsigned>(ImGui::GetIO().Fonts->TexID);
        editor.uiFrame_.Shutdown();
        editor.imguiReady_ = false;
        return texture;
    }
    static void SetRayTracing(EditorEngine& editor, bool enabled) {
        auto& overrides = editor.editorWorld_->GetScene().renderOverrides;
        overrides.rayTracing = enabled;
    }
};

class FRenderThreadTestEditor final : public EditorEngine {
public:
    GLFWwindow* Window() const { return window_; }
};

static bool CheckThreadedDeveloperFailure(FRenderThreadTestEditor& editor)
{
    if (!IsRenderingThreadRunning()) return false;
    UWorld world;
    FRenderTarget invalidTarget;
    FRenderFeatures features;
    FRenderQuality quality;
    FBackendSelection backend = editor.RayTracingBackendSelection();
    FDeveloperRenderFrame frame{&world, &world.GetCamera(), &invalidTarget,
        &features, &quality, &backend, editor.ContextGeneration(), 2};
    std::vector<std::string> warnings;
    FDeveloperOverrideController controller(CreateDeveloperWorldRenderRoute,
        [&](const std::string& warning) { warnings.push_back(warning); });
    if (!controller.Apply(ELegacyRendererOverride::SoftwareRasterizer)) return false;
    int normalCalls = 0;
    const bool failedFrame = controller.Render(frame, [&] { ++normalCalls; return true; });
    const bool disabled = controller.ActiveOverride() == ELegacyRendererOverride::None;
    const bool warned = !warnings.empty() && warnings.back().find("legacy render failed") != std::string::npos;
    const bool noDoubleDraw = normalCalls == 0;
    const bool nextFrame = controller.Render(frame, [&] { ++normalCalls; return true; });
    return !failedFrame && disabled && warned && noDoubleDraw && nextFrame && normalCalls == 1;
}

struct FRenderThreadTestRun {
    std::array<std::uint64_t, 300> frameHashes{};
    int glErrors = 0;
    int removedProxies = 0;
    bool materialApplied = false;
    bool geometryApplied = false;
    bool targetNamesReleased = false;
    bool fontNameReleased = false;
    bool developerFailureRecovered = false;
    FRenderThreadTiming timing;
    FWorldRendererStats shutdownStats;
};

static FRenderThreadTestRun RunRenderThreadTest(bool threaded, const std::filesystem::path& work)
{
    std::filesystem::create_directories(work / "Content");
    std::filesystem::create_directories(work / "Config");
    std::filesystem::current_path(work);
    auto results = std::make_shared<FRenderThreadTestRun>();
    FRenderThreadTestEditor editor;
    if (!editor.Init(640, 480, "Render Thread Self-Test")) { results->glErrors = -1; return *results; }
    FConsoleManager::Get().FindConsoleVariable("r.RenderThread")->Set(threaded ? "1" : "0");
    FEngineLoop loop;
    loop.Init(editor);
    if (IsRenderingThreadRunning() != threaded) ++results->glErrors;
    FEditorDeletionTestAccess::Prepare(editor);
    FEditorDeletionTestAccess::SetRayTracing(editor, true);
    if (threaded) results->developerFailureRecovered = CheckThreadedDeveloperFailure(editor);
    const auto before = GetRenderThreadTiming();
    const auto presentErrorsBefore = RenderPresentErrorCount();
    SetRenderPresentErrorChecking(true);
    AActor* spawned = nullptr;
    for (int frame = 0; frame < 300; ++frame) {
        const int step = frame % 30;
        if (step == 0) {
            glfwSetWindowSize(editor.Window(), 640 + (frame / 30 % 2) * 32, 480);
            FEditorDeletionTestAccess::Play(editor);
            UWorld* world = FEditorDeletionTestAccess::PIE(editor);
            spawned = new AActor();
            auto* mesh = new UMeshComponent();
            mesh->mesh = UMesh::Resolve("Cube 0.5 0.5 0.5");
            mesh->meshRef = "Cube 0.5 0.5 0.5";
            spawned->SetMesh(mesh); spawned->SetActorLocation({1, 0, -5}); world->Spawn(spawned);
        }
        if (step == 15) {
            UWorld* world = FEditorDeletionTestAccess::PIE(editor);
            FScene* scene = world->GetRenderScene();
            auto removed = std::make_shared<std::uint64_t>();
            SubmitRenderingCommand("SelfTestBeforeRemove", [scene, removed] { *removed = scene->Stats().removes; });
            world->Destroy(spawned); spawned = nullptr;
            SubmitRenderingCommand("SelfTestAfterRemove", [scene, removed, results] {
                if (scene->Stats().removes == *removed + 1) ++results->removedProxies;
            });
        }
        if (frame == 126) {
            FlushRenderingCommands();
            UMeshComponent* cube = FEditorDeletionTestAccess::Cube(editor);
            cube->mesh->material.baseColor = {0.3f, 0.7f, 0.4f};
            cube->mesh->material.MarkRuntimeDirty();
        }
        if (frame == 216) {
            UMeshComponent* cube = FEditorDeletionTestAccess::Cube(editor);
            cube->meshRef = "Cube 0.75 0.5 0.5";
            cube->mesh = UMesh::Resolve(cube->meshRef);
            cube->MarkRenderStateDirty();
        }
        loop.Tick();
        const auto& target = FEditorDeletionTestAccess::Target(editor);
        const auto texture = target.ColorTexture();
        const int width = target.Width(), height = target.Height();
        if (frame == 126 || frame == 216) {
            auto* cube = FEditorDeletionTestAccess::Cube(editor);
            auto* scene = FEditorDeletionTestAccess::PIE(editor)->GetRenderScene();
            const auto owner = reinterpret_cast<std::uintptr_t>(cube->GetOwner());
            const UMesh* mesh = cube->mesh;
            const auto revision = mesh->material.RuntimeRevision();
            SubmitRenderingCommand("SelfTestEditedProxy", [results, scene, owner, mesh, revision, frame] {
                for (auto* primitive : scene->Proxies) {
                    auto* proxy = dynamic_cast<FMeshSceneProxy*>(primitive);
                    if (!proxy || proxy->Owner != owner) continue;
                    if (frame == 126) {
                        for (const auto& material : proxy->Snapshot.materialSlots)
                            if (material.source == &mesh->material && material.runtimeRevision == revision &&
                                material.baseColor == glm::vec3(0.3f, 0.7f, 0.4f))
                                results->materialApplied = true;
                    } else if (proxy->Snapshot.mesh == mesh && proxy->Snapshot.hasBounds &&
                               proxy->Snapshot.boundsMin.x == -0.75f && proxy->Snapshot.boundsMax.x == 0.75f)
                        results->geometryApplied = true;
                }
            });
        }
        if (frame % 30 == 10 || frame % 30 == 20 || frame == 125 || frame == 126 || frame == 215 || frame == 216) SubmitRenderingCommand("SelfTestReadback", [results, frame, texture, width, height] {
            if (!texture || width <= 0 || height <= 0) return;
            GLint previous = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
            glBindTexture(GL_TEXTURE_2D, texture);
            std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
            glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
            std::uint64_t hash = 1469598103934665603ull;
            for (auto byte : pixels) { hash ^= byte; hash *= 1099511628211ull; }
            results->frameHashes[frame] = hash;
            if (glGetError() != GL_NO_ERROR) ++results->glErrors;
        });
        if (step == 29) FEditorDeletionTestAccess::Stop(editor);
    }
    const unsigned targetTexture = FEditorDeletionTestAccess::Target(editor).ColorTexture();
    const unsigned targetFramebuffer = FEditorDeletionTestAccess::Target(editor).Identity();
    std::thread releasePending;
    if (threaded) {
        auto started = std::make_shared<std::promise<void>>();
        auto release = std::make_shared<std::promise<void>>();
        auto startedFuture = started->get_future();
        auto releaseFuture = release->get_future().share();
        SubmitRenderingCommand("SelfTestShutdownPending", [started, releaseFuture] {
            started->set_value(); releaseFuture.wait();
        });
        startedFuture.wait();
        releasePending = std::thread([release] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20)); release->set_value();
        });
    }
    loop.Exit();
    if (releasePending.joinable()) releasePending.join();
    SetRenderPresentErrorChecking(false);
    results->glErrors += static_cast<int>(RenderPresentErrorCount() - presentErrorsBefore);
    results->shutdownStats = editor.RendererStats();
    const unsigned fontTexture = FEditorDeletionTestAccess::CloseUI(editor);
    results->targetNamesReleased = targetTexture && targetFramebuffer &&
        !glIsTexture(targetTexture) && !glIsFramebuffer(targetFramebuffer);
    results->fontNameReleased = fontTexture && !glIsTexture(fontTexture);
    if (glGetError() != GL_NO_ERROR) ++results->glErrors;
    results->timing = GetRenderThreadTiming();
    results->timing.renderThreadFrames -= before.renderThreadFrames;
    results->timing.overlappingFrames -= before.overlappingFrames;
    return *results;
}

class FRenderThreadIniTestApp final : public Engine {
public:
    bool SawRenderThread() const { return sawRenderThread_; }
protected:
    void Render() override {
        sawRenderThread_ = sawRenderThread_ || (IsRenderingThreadRunning() && glfwGetCurrentContext() == nullptr);
        if (++frames_ == 3) glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
private:
    int frames_ = 0;
    bool sawRenderThread_ = false;
};

static bool RunRenderThreadIniTest(const std::filesystem::path& work, bool explicitSetting)
{
    std::filesystem::create_directories(work / "Setting");
    std::filesystem::current_path(work);
    { std::ofstream ini("Setting/DefaultEngine.ini"); ini << (explicitSetting ? "[Render]\nRenderThread=1\n" : "[Render]\nShadows=1\n"); }
    { std::ofstream project("ThreadTest.proj"); project << "[Project]\nProjectName=ThreadTest\n"; }
    FRenderThreadIniTestApp app;
    if (!app.Init(64, 64, "Render Thread INI Self-Test")) return false;
    FConsoleManager::Get().FindConsoleVariable("r.RenderThread")->Set("0");
    const std::string project = (work / "ThreadTest.proj").string();
    const int result = app.Run(project.c_str());
    return result == 0 && app.SawRenderThread();
}

static int RunRenderThreadSelfTest()
{
#if defined(_MSC_VER) && defined(_DEBUG)
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    const auto original = std::filesystem::current_path();
    const auto root = std::filesystem::temp_directory_path() /
        ("render-thread-selftest-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct FCleanup {
        std::filesystem::path original, root;
        ~FCleanup() { std::error_code ec; std::filesystem::current_path(original, ec); std::filesystem::remove_all(root, ec); }
    } cleanup{original, root};
    auto off = RunRenderThreadTest(false, root / "off");
    auto on = RunRenderThreadTest(true, root / "on");
    StartRenderingThread(ERenderThreadMode::Off, {});
    const auto reset = GetRenderThreadTiming();
    const bool resetOK = reset.renderThreadFrames == 0 && reset.overlappingFrames == 0 &&
        reset.gameThreadMs == 0 && reset.renderThreadMs == 0 && reset.overlapMs == 0;
    const bool iniExplicitOK = RunRenderThreadIniTest(root / "ini", true);
    const bool iniDefaultOK = RunRenderThreadIniTest(root / "ini-default", false);
    const bool iniOK = iniExplicitOK && iniDefaultOK;
    std::filesystem::current_path(original);
    std::error_code cleanupError;
    std::filesystem::remove_all(root, cleanupError);
    const bool cleanupOK = !cleanupError && !std::filesystem::exists(root);
    int mismatch = 0, checked = 0;
    for (int i = 0; i < 300; ++i) {
        if (off.frameHashes[i] || on.frameHashes[i]) ++checked;
        if (off.frameHashes[i] != on.frameHashes[i]) ++mismatch;
    }
    const bool released = off.targetNamesReleased && on.targetNamesReleased &&
        off.fontNameReleased && on.fontNameReleased && on.shutdownStats.rayResourceAllocations > 0 &&
        off.shutdownStats.rayResourceAllocations > 0 &&
        off.shutdownStats.rayResourceAllocations == off.shutdownStats.rayReleasedResources &&
        on.shutdownStats.rayResourceAllocations == on.shutdownStats.rayReleasedResources &&
        on.shutdownStats.liveRayOutputTextures == 0 && on.shutdownStats.liveRayBLAS == 0 &&
        on.shutdownStats.liveGBufferTextures == 0 && on.shutdownStats.liveGBufferFramebuffers == 0 &&
        on.shutdownStats.liveMaterialTextures == 0 && on.shutdownStats.liveEnvironmentTextures == 0 &&
        on.shutdownStats.liveHybridHDRTextures == 0 && on.shutdownStats.liveHybridFramebuffers == 0 &&
        on.shutdownStats.liveReconstructionTextures == 0 && on.shutdownStats.liveReconstructionFramebuffers == 0;
    const bool edits = off.materialApplied && on.materialApplied && off.geometryApplied && on.geometryApplied &&
        off.frameHashes[125] && off.frameHashes[126] && off.frameHashes[125] != off.frameHashes[126] &&
        off.frameHashes[215] && off.frameHashes[216] && off.frameHashes[215] != off.frameHashes[216] &&
        on.frameHashes[125] && on.frameHashes[126] && on.frameHashes[125] != on.frameHashes[126] &&
        on.frameHashes[215] && on.frameHashes[216] && on.frameHashes[215] != on.frameHashes[216];
    const bool ok = !off.glErrors && !on.glErrors && off.removedProxies == 10 && on.removedProxies == 10 &&
        on.timing.renderThreadFrames >= 300 && on.shutdownStats.renderThreadFrames >= 300 &&
        on.timing.overlappingFrames >= 150 && checked == 24 && !mismatch && released && iniOK && edits && cleanupOK && resetOK &&
        on.developerFailureRecovered;
    std::printf("[%s] render-thread: frames=%llu overlap=%llu errors=%d/%d removed=%d/%d checked=%d mismatches=%d released=%d\n",
        ok ? "PASS" : "FAIL", on.timing.renderThreadFrames, on.timing.overlappingFrames,
        off.glErrors, on.glErrors, off.removedProxies, on.removedProxies, checked, mismatch, int(released));
    std::printf("ray allocations/releases: off=%llu/%llu on=%llu/%llu; target names off/on=%d/%d, font names off/on=%d/%d\n",
        off.shutdownStats.rayResourceAllocations, off.shutdownStats.rayReleasedResources,
        on.shutdownStats.rayResourceAllocations, on.shutdownStats.rayReleasedResources,
        int(off.targetNamesReleased), int(on.targetNamesReleased), int(off.fontNameReleased), int(on.fontNameReleased));
    std::printf("INI explicit On and missing-key default start worker with game context detached: %s\n", iniOK ? "PASS" : "FAIL");
    std::printf("material/geometry active proxy and next-frame hash: %s\n", edits ? "PASS" : "FAIL");
    std::printf("temporary selftest directory removed: %s\n", cleanupOK ? "PASS" : "FAIL");
    std::printf("On-to-Off timing snapshot reset: %s\n", resetOK ? "PASS" : "FAIL");
    std::printf("threaded developer failure disables override and recovers next frame: %s\n", on.developerFailureRecovered ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

class FRenderThreadEvidenceGame final : public GameEngine {
public:
    FRenderThreadEvidenceGame(bool rt) : GameEngine(""), rt_(rt) {}
    GLFWwindow* Window() const { return window_; }
protected:
    UWorld* WorldSetting() override {
        auto* world = new UWorld();
        auto* actor = new AActor();
        auto* mesh = new UMeshComponent();
        mesh->meshRef = "Cube 0.5 0.5 0.5"; mesh->mesh = UMesh::Resolve(mesh->meshRef);
        actor->SetMesh(mesh); actor->SetActorLocation({0, 0, -5}); world->Spawn(actor);
        auto* light = new ALight(new PointLightComponent({1, 1, 1}, {20, 20, 20}));
        light->SetActorLocation({-2, 3, -3}); world->Spawn(light);
        world->GetScene().renderOverrides.rayTracing = rt_;
        return world;
    }
private:
    bool rt_;
};

static bool CaptureRenderThreadEvidence(Engine& app, FEngineLoop& loop, std::filesystem::path output)
{
    output.replace_extension(".png");
    auto result=app.RequestScreenshot(output.string()); loop.Tick(); std::string error;
    return app.FlushScreenshots(result,error);
}

static int RunRenderThreadEvidence()
{
    const auto original = std::filesystem::current_path();
    const auto root = std::filesystem::absolute(".superpowers/sdd/2026-12-07-engine-refactor-batch11-render-thread/task3-evidence");
    std::filesystem::create_directories(root);
    int failures = 0;
    for (bool threaded : {false, true}) for (bool rt : {false, true}) for (bool editorMode : {true, false}) {
        const std::string name = std::string(editorMode ? "editor" : "game") + (threaded ? "-thread-on" : "-thread-off") + (rt ? "-rt-on" : "-rt-off");
        const auto work = root / (name + "-work");
        std::filesystem::create_directories(work / "Content");
        std::filesystem::create_directories(work / "Config");
        std::filesystem::current_path(work);
        if (editorMode) {
            FRenderThreadTestEditor app;
            if (!app.Init(800, 600, name.c_str())) { ++failures; continue; }
            FConsoleManager::Get().FindConsoleVariable("r.RenderThread")->Set(threaded ? "1" : "0");
            FEngineLoop loop; loop.Init(app);
            FEditorDeletionTestAccess::Prepare(app);
            FEditorDeletionTestAccess::SetRayTracing(app, rt);
            for (int i = 0; i < 8; ++i) loop.Tick();
            if (!CaptureRenderThreadEvidence(app, loop, root / (name + ".ppm"))) ++failures;
            const auto stats = app.RendererStats();
            const bool routeOK = IsRenderingThreadRunning() == threaded &&
                (rt ? MatchesRayEvidence(app.RayTracingBackendSelection().selected, stats.activeRayBackend,
                                         stats.rayDraws, stats.backendReason) : stats.rayFactoryCalls == 0);
            std::printf("[%s] evidence %s backend=%d\n", routeOK ? "PASS" : "FAIL", name.c_str(), int(stats.activeRayBackend));
            if (!routeOK) ++failures;
            loop.Exit();
        } else {
            FRenderThreadEvidenceGame app(rt);
            if (!app.Init(800, 600, name.c_str())) { ++failures; continue; }
            FConsoleManager::Get().FindConsoleVariable("r.RenderThread")->Set(threaded ? "1" : "0");
            FEngineLoop loop; loop.Init(app);
            for (int i = 0; i < 8; ++i) loop.Tick();
            if (!CaptureRenderThreadEvidence(app, loop, root / (name + ".ppm"))) ++failures;
            const auto stats = app.RendererStats();
            const bool routeOK = IsRenderingThreadRunning() == threaded &&
                (rt ? MatchesRayEvidence(app.RayTracingBackendSelection().selected, stats.activeRayBackend,
                                         stats.rayDraws, stats.backendReason) : stats.rayFactoryCalls == 0);
            std::printf("[%s] evidence %s backend=%d\n", routeOK ? "PASS" : "FAIL", name.c_str(), int(stats.activeRayBackend));
            if (!routeOK) ++failures;
            loop.Exit();
        }
    }
    std::filesystem::current_path(original);
    return failures ? 1 : 0;
}

static int RunRenderThreadDefaultEvidence()
{
    const auto original = std::filesystem::current_path();
    const auto root = std::filesystem::absolute(".superpowers/sdd/2026-12-07-engine-refactor-batch11-render-thread/task3-evidence");
    const auto work = root / "default-on-editor-work";
    std::filesystem::create_directories(work / "Content");
    std::filesystem::create_directories(work / "Config");
    std::filesystem::current_path(work);
    bool ok = false;
    {
        FRenderThreadTestEditor app;
        if (app.Init(800, 600, "Default Render Thread Editor")) {
            auto* cvar = FConsoleManager::Get().FindConsoleVariable("r.RenderThread");
            const bool defaultOn = cvar && cvar->GetInt() == 1;
            FEngineLoop loop; loop.Init(app);
            const bool running = IsRenderingThreadRunning();
            FEditorDeletionTestAccess::Prepare(app);
            for (int i = 0; i < 8; ++i) loop.Tick();
            ok = defaultOn && running && CaptureRenderThreadEvidence(app, loop, root / "default-on-editor.ppm");
            loop.Exit();
        }
    }
    std::filesystem::current_path(original);
    std::printf("[%s] default editor render thread On\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int RunRHISelectionGates()
{
    const auto original = std::filesystem::current_path();
    const auto root = std::filesystem::temp_directory_path() /
        ("rhi-selection-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root / "Config");
    struct Cleanup { std::filesystem::path original, root; ~Cleanup() {
        std::error_code ec; std::filesystem::current_path(original, ec); std::filesystem::remove_all(root, ec);
    }} cleanup{original, root};
    std::filesystem::current_path(root);
    int checks = 0, failures = 0;
    auto check = [&](bool value, const char* label) {
        std::printf("[%s] %s\n", value ? "PASS" : "FAIL", label);
        ++checks; if (!value) ++failures;
    };
    char exe[] = "test", gl[] = "--rhi=gl", vk[] = "--rhi=vulkan", bad[] = "--rhi=bogus";
    char* none[] = {exe, nullptr}; char* glArgs[] = {exe, gl, nullptr};
    char* vkArgs[] = {exe, vk, nullptr}; char* badArgs[] = {exe, bad, nullptr};
    std::string reason;
    check(ResolveRHIBackend(1, none, true, reason) == ERHIBackend::Vulkan, "Editor default Vulkan");
    FDeveloperSettings settings; settings.rhi = ERHIBackend::Vulkan;
    check(settings.Save("Config/DeveloperSettings.ini"), "save Vulkan Developer Settings");
    check(ResolveRHIBackend(1, none, true, reason) == ERHIBackend::Vulkan, "Editor settings Vulkan");
    check(ResolveRHIBackend(2, glArgs, true, reason) == ERHIBackend::OpenGL, "command-line GL overrides Vulkan setting");
    check(ResolveRHIBackend(2, vkArgs, false, reason) == ERHIBackend::Vulkan, "Game command-line Vulkan");
    settings.rhi = ERHIBackend::OpenGL;
    check(settings.Save("Config/DeveloperSettings.ini"), "save OpenGL Developer Settings");
    check(ResolveRHIBackend(1, none, true, reason) == ERHIBackend::OpenGL, "Editor settings OpenGL");
    check(ResolveRHIBackend(1, none, false, reason) == ERHIBackend::Vulkan, "Game ignores Editor settings");
    check(ResolveRHIBackend(2, vkArgs, true, reason) == ERHIBackend::Vulkan, "command-line Vulkan overrides OpenGL settings");
    settings.rhi = ERHIBackend::Vulkan;
    check(settings.Save("Config/DeveloperSettings.ini"), "save default Vulkan");
    { std::ifstream in("Config/DeveloperSettings.ini"); const std::string text((std::istreambuf_iterator<char>(in)), {});
      check(text.find("RHI=") == std::string::npos, "default Vulkan omitted from settings"); }
    check(ResolveRHIBackend(1, none, true, reason) == ERHIBackend::Vulkan, "missing settings RHI defaults Vulkan");
    check(ResolveRHIBackend(2, badArgs, true, reason) == ERHIBackend::Vulkan, "unknown command-line RHI falls back to Vulkan");
    { std::ofstream out("Config/DeveloperSettings.ini"); out << "[Rendering]\nRHI=Vulkan\n"; }
    check(ResolveRHIBackend(1, none, true, reason) == ERHIBackend::Vulkan, "RHI-only Editor settings");
    { std::ofstream out("Config/DeveloperSettings.ini");
      out << "[Rendering]\nLegacyOverride=None\nShowDeprecatedFeatures=true\nShowExperimentalWarnings=true\nRHI=bad\n"; }
    std::vector<std::string> warnings;
    const auto invalid = FDeveloperSettings::Load("Config/DeveloperSettings.ini", [&](const std::string& warning) { warnings.push_back(warning); });
    check(invalid.rhi == ERHIBackend::Vulkan && warnings.size() == 1, "invalid settings RHI warns once and falls back");
    check(ResolveRHIBackend(1, none, true, reason) == ERHIBackend::Vulkan, "invalid settings resolve to Vulkan");
    {
        const std::string warning = "OpenGL RHI is deprecated (diagnostic only); use Vulkan";
        auto checkGLWarning = [&](int count, char** args, Engine::Role role, const char* expectedReason, const char* label) {
            char** oldArgs = __argv; const int oldCount = __argc;
            __argv = args; __argc = count;
            std::ostringstream diagnostic; auto* oldBuffer = std::cerr.rdbuf(diagnostic.rdbuf());
            bool selected = false;
            { Engine app(role); selected = app.Init(64, 64, "RHI selection selftest") && app.RHIBackend() == ERHIBackend::OpenGL; }
            std::cerr.rdbuf(oldBuffer); __argv = oldArgs; __argc = oldCount;
            const std::string text = diagnostic.str(); const auto pos = text.find(warning);
            check(selected && pos != std::string::npos && text.find(warning, pos + warning.size()) == std::string::npos && text.find(expectedReason) != std::string::npos, label);
        };
        checkGLWarning(2, glArgs, Engine::Role::Game, "command line: OpenGL", "command-line OpenGL emits one deprecation warning");
        { std::ofstream out("Config/DeveloperSettings.ini"); out << "[Rendering]\nRHI=OpenGL\n"; }
        checkGLWarning(1, none, Engine::Role::Editor, "Editor Developer Settings", "settings OpenGL emits one deprecation warning");
    }
    {
        char force[] = "--vulkan-force-unavailable";
        char* forcedArgs[] = {exe, force, nullptr};
        char** oldArgs = __argv; const int oldCount = __argc;
        __argv = forcedArgs; __argc = 2;
        std::ostringstream diagnostic; auto* oldBuffer = std::cerr.rdbuf(diagnostic.rdbuf());
        bool fallback = false;
        { Engine app; fallback = app.Init(64, 64, "RHI fallback selftest") &&
            app.RHIBackend() == ERHIBackend::OpenGL && app.VulkanInitResult() == EVulkanInitResult::Unavailable; }
        std::cerr.rdbuf(oldBuffer); __argv = oldArgs; __argc = oldCount;
        const std::string warning = "OpenGL RHI is deprecated (diagnostic only); use Vulkan";
        const std::string text = diagnostic.str(); const auto pos = text.find(warning);
        check(fallback, "forced unavailable falls back to OpenGL");
        check(pos != std::string::npos && text.find(warning, pos + warning.size()) == std::string::npos &&
            text.find("forced unavailable") != std::string::npos, "fallback emits one deprecation warning with reason");
    }
    std::printf("RHI selection: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

class FVulkanSmokeApp final : public Engine {
public:
    GLFWwindow* Window() const { return window_; }
};

static bool VulkanDeviceUnavailable(const Engine& app) {
    const auto result=app.VulkanInitResult();
    return result==EVulkanInitResult::Unavailable || result==EVulkanInitResult::RequestedDeviceNotFound;
}

// Returns -1 while the requested backend is available, otherwise an exit code.
static int CheckRequestedVulkan(const Engine& app, bool requested, FEngineLoop* loop = nullptr) {
    if (!requested || app.RHIBackend() == ERHIBackend::Vulkan) return -1;
    const bool unavailable = VulkanDeviceUnavailable(app);
    if (loop) loop->Exit();
    if (unavailable) { std::printf("SKIP: Vulkan backend unavailable\n"); return 0; }
    std::fprintf(stderr, "Vulkan backend requested but unavailable after initialization\n"); return 1;
}
static bool RequestedVulkan(bool editor = false) {
    std::string reason;
    return ResolveRHIBackend(__argc, __argv, editor, reason) == ERHIBackend::Vulkan;
}

static int RunVulkanValidationSelfTest() {
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set("0");
    FVulkanSmokeApp app;
    if (!app.Init(320, 240, "Vulkan validation selftest")) return 1;
    if (const int status=CheckRequestedVulkan(app, true); status>=0) return status;
    FEngineLoop loop;
    try {
        if (loop.Init(app) != 0) return 1;
        if (const int status=CheckRequestedVulkan(app, true, &loop); status>=0) return status;
        loop.Exit();
        const auto count = app.VulkanValidationMessageCount();
        std::printf("[Vulkan validation selftest] validation=%u\n", count);
        return count > 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[Vulkan validation selftest] %s\n", e.what());
        loop.Exit(); return 1;
    }
}

// Negative control: deliberately issue overlapping transfer writes without a
// dependency; synchronization validation must report the WAW hazard.
static int RunVulkanSyncValidationProbe() {
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread",1,"Render thread mode")->Set("0");
    FVulkanSmokeApp app;
    if (!app.Init(64,64,"Synchronization validation probe")) return 1;
    if (const int status=CheckRequestedVulkan(app, true); status>=0) return status;
    FEngineLoop loop;
    try {
        if(loop.Init(app)!=0) return 1;
        if (const int status=CheckRequestedVulkan(app, true, &loop); status>=0) return status;
        auto* device=app.VulkanDevice(); const auto info=device->NativeInfo();
        VkBuffer buffer=VK_NULL_HANDLE; VkDeviceMemory memory=VK_NULL_HANDLE;
        VkBufferCreateInfo desc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        desc.size=256; desc.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT; desc.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        if(vkCreateBuffer(info.device,&desc,nullptr,&buffer)!=VK_SUCCESS) throw std::runtime_error("probe buffer creation failed");
        VkMemoryRequirements requirements{}; vkGetBufferMemoryRequirements(info.device,buffer,&requirements);
        VkPhysicalDeviceMemoryProperties properties{}; vkGetPhysicalDeviceMemoryProperties(info.physicalDevice,&properties);
        uint32_t type=0; while(type<properties.memoryTypeCount && !(requirements.memoryTypeBits & (1u<<type))) ++type;
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize=requirements.size; allocation.memoryTypeIndex=type;
        if(type==properties.memoryTypeCount || vkAllocateMemory(info.device,&allocation,nullptr,&memory)!=VK_SUCCESS ||
           vkBindBufferMemory(info.device,buffer,memory,0)!=VK_SUCCESS) throw std::runtime_error("probe buffer memory failed");
        if(!device->BeginFrame()) throw std::runtime_error("probe frame unavailable");
        const auto command=device->CurrentFrameCommandBuffer();
        vkCmdFillBuffer(command,buffer,0,256,0);
        vkCmdFillBuffer(command,buffer,0,256,1);
        const auto count=device->ValidationMessageCount();
        device->PresentRendered(); device->WaitIdle();
        vkDestroyBuffer(info.device,buffer,nullptr); vkFreeMemory(info.device,memory,nullptr);
        loop.Exit();
        std::printf("[Vulkan sync probe] validation=%u\n",count);
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"[Vulkan sync probe] %s\n",e.what()); try{loop.Exit();}catch(...){} return 1;
    }
}

static int RunVulkanRHISelfTest() {
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set("0");
    FVulkanSmokeApp app;
    if (!app.Init(320, 240, "Vulkan RHI selftest")) return 1;
    if (const int status=CheckRequestedVulkan(app, true); status>=0) return status;
    FEngineLoop loop;
    try {
        if (loop.Init(app) != 0) return 1;
        if (const int status=CheckRequestedVulkan(app, true, &loop); status>=0) return status;
        auto* device = app.VulkanDevice();
        struct Vertex { float p[3], color[3]; };
        const Vertex vertices[] = {{{-0.5f,-0.5f,0.5f},{1,0,0}}, {{0.5f,-0.5f,0.5f},{0,1,0}}, {{0,0.5f,0.5f},{0,0,1}}};
        const uint32_t indices[] = {0, 1, 2};
        FRHIGraphicsPipelineDesc desc; desc.shaderName = "TestCube"; desc.colorFormats = {ERHIPixelFormat::SRGBA8};
        desc.vertexLayout.stride = sizeof(Vertex);
        FRHIVertexAttribute position; position.location = 0; position.components = 3; position.offset = 0;
        FRHIVertexAttribute color = position; color.location = 1; color.offset = sizeof(float) * 3;
        desc.vertexLayout.attributes = {position, color};
        std::string error;
        auto* first = device->GetOrCreatePipeline(desc, error);
        auto* cached = device->GetOrCreatePipeline(desc, error);
        desc.cullMode = ERHICullMode::Back; auto* differentCull = device->GetOrCreatePipeline(desc, error);
        desc.permutationId = 1; auto* second = device->GetOrCreatePipeline(desc, error);
        auto probeDesc = desc; probeDesc.shaderName = "ReflectionProbe"; probeDesc.permutationId = 0; probeDesc.vertexLayout = {};
        auto* probe = device->GetOrCreatePipeline(probeDesc, error);
        auto vb = device->CreateBuffer(ERHIBufferUsage::Vertex, vertices, sizeof(vertices));
        auto ib = device->CreateBuffer(ERHIBufferUsage::Index, indices, sizeof(indices));
        const bool cacheOK = first && first == cached && first == differentCull && second && first != second &&
                             probe && probe->UniformLocation("tint") == 64 && probe->UniformLocation(nullptr) == -1;
        auto draw = [&]() {
            if (!device->BeginFrame()) return false;
            FVulkanCommandList commands(*device); FRHIRenderPassDesc pass; commands.BeginRenderPass(pass);
            commands.SetPipeline(*first); commands.SetCullMode(ERHICullMode::None);
            commands.SetVertexInput(*vb, desc.vertexLayout, ib.get());
            commands.SetUniform(first->UniformLocation("uViewProj"), glm::mat4(1.0f));
            commands.SetUniform(first->UniformLocation("uModel"), glm::mat4(1.0f));
            commands.DrawIndexed(3, 0); commands.EndRenderPass();
            const bool result = commands.CheckError("selftest", error); device->PresentRendered(); return result;
        };
        bool ok = cacheOK && vb && ib && draw();
        glfwSetWindowSize(app.Window(), 400, 300); glfwPollEvents();
        const bool resizeOK = ok && draw(); ok = ok && resizeOK;
        const auto releasedBefore = device->RetiredBufferReleaseCount();
        for (int i = 0; i < 16 && ok; ++i) {
            auto temporary = device->CreateBuffer(ERHIBufferUsage::Vertex, nullptr, sizeof(vertices));
            ok = temporary && device->UpdateBuffer(*temporary, vertices, sizeof(vertices)) && draw();
            temporary.reset();
        }
        const auto releasedDuring = device->RetiredBufferReleaseCount() - releasedBefore;
        ok = ok && releasedDuring >= 12;
        std::printf("[Vulkan RHI selftest] continuous-retired-releases=%llu\n", static_cast<unsigned long long>(releasedDuring));
        const auto oldGeneration = device->ContextGeneration();
        device->Shutdown();
        const bool initialized = device->Initialize(app.Window(), true, error) == EVulkanInitResult::Ok;
        const bool generationOK = initialized && vb && device->ContextGeneration() != oldGeneration &&
                                  !device->UpdateBuffer(*vb, vertices, sizeof(vertices));
        if (initialized) {
            device->RequestResize(400, 300);
            if (device->BeginFrame()) { const float clear[4] = {0,0,0,1}; device->ClearAndPresent(clear); }
            else ok = false;
        }
        ok = ok && generationOK;
        vb.reset(); ib.reset(); loop.Exit();
        const auto validation = app.VulkanValidationMessageCount();
        std::printf("[Vulkan RHI selftest] cache=%s resize=%s generation=%s draw=%s validation=%u %s\n",
                    cacheOK ? "PASS" : "FAIL", resizeOK ? "PASS" : "FAIL", generationOK ? "PASS" : "FAIL", ok ? "PASS" : "FAIL", validation, error.c_str());
        return ok && validation == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[Vulkan RHI selftest] %s\n", e.what()); loop.Exit(); return 1;
    }
}

struct FCubeCompareVertex { glm::vec3 position, color; };
static void BuildCompareCube(std::vector<FCubeCompareVertex>& vertices, std::vector<uint32_t>& indices) {
    const glm::vec3 faces[6][4] = {
        {{-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}}, {{1,-1,-1},{-1,-1,-1},{-1,1,-1},{1,1,-1}},
        {{1,-1,1},{1,-1,-1},{1,1,-1},{1,1,1}}, {{-1,-1,-1},{-1,-1,1},{-1,1,1},{-1,1,-1}},
        {{-1,1,1},{1,1,1},{1,1,-1},{-1,1,-1}}, {{-1,-1,-1},{1,-1,-1},{1,-1,1},{-1,-1,1}}
    };
    const glm::vec3 colors[] = {{.8f,.1f,.1f},{.1f,.8f,.1f},{.1f,.2f,.9f},{.8f,.7f,.1f},{.8f,.2f,.7f},{.1f,.8f,.8f}};
    for (uint32_t face = 0; face < 6; ++face) {
        for (const auto& p : faces[face]) vertices.push_back({p, colors[face]});
        const uint32_t base = face * 4;
        for (uint32_t i : {0u,1u,2u,0u,2u,3u}) indices.push_back(base + i);
    }
}
static glm::mat4 CompareModel(glm::vec3 position, glm::vec3 degrees, glm::vec3 scale) {
    glm::mat4 model = glm::translate(glm::mat4(1.0f), position);
    model = glm::rotate(model, degrees.x, glm::vec3(1,0,0));
    model = glm::rotate(model, degrees.y, glm::vec3(0,1,0));
    model = glm::rotate(model, degrees.z, glm::vec3(0,0,1));
    return glm::scale(model, scale);
}
static int RunRHICubeCompare(int argc, char** argv) {
    std::string output, deviceName; bool depth = false, threaded = true;
    for (int i = 2; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg.rfind("--output=", 0) == 0) output = arg.substr(9);
        else if (arg.rfind("--device=", 0) == 0) deviceName = arg.substr(9);
        else if (arg == "--thread=0") threaded = false;
        else if (arg == "--depth") depth = true;
    }
    if (output.empty()) { std::fprintf(stderr, "comparison requires --output\n"); return 2; }
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set(threaded ? "1" : "0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device", "", "Vulkan device")->Set(deviceName.c_str());
    FVulkanSmokeApp app;
    if (!app.Init(320, 240, "RHI cube compare")) return 1;
    if (const int status=CheckRequestedVulkan(app, RequestedVulkan()); status>=0) return status;
    FEngineLoop loop;
    try {
        if (loop.Init(app) != 0) return 1;
        if (const int status=CheckRequestedVulkan(app, RequestedVulkan(), &loop); status>=0) return status;
        bool success = false; std::string error;
        SubmitRenderingCommand("RHICubeCompare", [&] {
            std::unique_ptr<FOpenGLDevice> gl;
            FRHIDevice* device = app.VulkanDevice();
            if (!device) { gl = std::make_unique<FOpenGLDevice>(app.ContextGeneration()); device = gl.get(); }
            std::vector<FCubeCompareVertex> vertices; std::vector<uint32_t> indices; BuildCompareCube(vertices, indices);
            auto vb = device->CreateBuffer(ERHIBufferUsage::Vertex, vertices.data(), vertices.size() * sizeof(vertices[0]));
            auto ib = device->CreateBuffer(ERHIBufferUsage::Index, indices.data(), indices.size() * sizeof(indices[0]));
            if (!vb || !ib) { error = "cube buffer creation failed"; return; }
            const char* vs = "#version 330 core\nlayout(location=0) in vec3 p; layout(location=1) in vec3 c; out vec3 color; uniform mat4 uViewProj; uniform mat4 uModel; void main(){gl_Position=uViewProj*uModel*vec4(p,1);color=c;}";
            const char* fsColor = "#version 330 core\nin vec3 color; out vec4 result; vec3 encode(vec3 x){return mix(12.92*x,1.055*pow(x,vec3(1.0/2.4))-0.055,step(vec3(0.0031308),x));} void main(){result=vec4(encode(color),1);}";
            const char* fsDepth = "#version 330 core\nout vec4 result; vec3 encode(vec3 x){return mix(12.92*x,1.055*pow(x,vec3(1.0/2.4))-0.055,step(vec3(0.0031308),x));} void main(){float d=clamp(1.0/(100.0*gl_FragCoord.w),0.0,1.0);result=vec4(encode(vec3(d)),1);}";
            FRHIGraphicsPipelineDesc desc; desc.shaderName = "TestCube"; desc.permutationId = depth ? 1u : 0u;
            desc.vertexSource = vs; desc.fragmentSource = depth ? fsDepth : fsColor; desc.depthTest = desc.depthWrite = true;
            desc.colorFormats = {ERHIPixelFormat::SRGBA8}; desc.vertexLayout.stride = sizeof(FCubeCompareVertex);
            FRHIVertexAttribute position; position.location=0; position.components=3; position.offset=offsetof(FCubeCompareVertex, position);
            FRHIVertexAttribute color = position; color.location=1; color.offset=offsetof(FCubeCompareVertex, color);
            desc.vertexLayout.attributes = {position, color};
            FRenderCamera camera; camera.eye = glm::vec3(0,0,4); camera.left=-0.65f; camera.rightPlane=0.65f; camera.bottom=-0.4875f; camera.top=0.4875f;
            const glm::mat4 viewProjection = BuildViewProjection(camera, device->ClipSpaceCorrection());
            const glm::mat4 models[] = {
                CompareModel({-.65f,.15f,0}, {12,19,7}, {.58f,.58f,.58f}),
                CompareModel({.05f,.30f,-.7f}, {21,-25,11}, {.60f,.60f,.60f}),
                CompareModel({1.15f,.2f,.15f}, {17,31,13}, {-.55f,.55f,.55f}),
                CompareModel({-.1f,-1.0f,-.2f}, {-14,27,9}, {.40f,.40f,.40f})
            };
            std::unique_ptr<FRHICommandList> commands; FRenderTarget target;
            if (app.VulkanDevice()) {
                if (!app.VulkanDevice()->BeginFrame()) { error = "Vulkan comparison frame unavailable"; return; }
                commands = std::make_unique<FVulkanCommandList>(*app.VulkanDevice());
            } else {
                target = FRenderTarget::DefaultFramebuffer(320, 240, app.ContextGeneration());
                glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(0,0,320,240);
                glDisable(GL_FRAMEBUFFER_SRGB); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_TRUE);
                glClearColor(0,0,0,1); glClearDepth(1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                commands = std::make_unique<FOpenGLCommandList>(app.ContextGeneration());
            }
            FRHIRenderPassDesc pass; pass.framebuffer = target.Identity(); pass.width=320; pass.height=240;
            commands->BeginRenderPass(pass);
            for (size_t i = 0; i < 4; ++i) {
                desc.cullMode = i == 3 ? ERHICullMode::None : ERHICullMode::Back;
                desc.frontFace = i == 2 ? ERHIFrontFace::CW : ERHIFrontFace::CCW;
                auto* pipeline = device->GetOrCreatePipeline(desc, error);
                if (!pipeline) break;
                commands->SetPipeline(*pipeline);
                commands->SetCullMode(desc.cullMode);
                commands->SetVertexInput(*vb, desc.vertexLayout, ib.get());
                commands->SetUniform(pipeline->UniformLocation("uViewProj"), viewProjection);
                commands->SetUniform(pipeline->UniformLocation("uModel"), models[i]);
                commands->DrawIndexed(static_cast<uint32_t>(indices.size()), 0);
            }
            commands->EndRenderPass();
            if (!error.empty() || !commands->CheckError("cube comparison", error)) return;
            FRHIReadbackResult captured; bool called=false;
            device->RequestBackbufferReadback([&](FRHIReadbackResult&& result){ captured=std::move(result); called=true; });
            if (app.VulkanDevice()) app.VulkanDevice()->PresentRendered();
            else gl->CapturePendingBackbuffer(320,240);
            device->FlushReadbacks();
            success=called && captured.ok && stbi_write_png(output.c_str(),320,240,4,captured.bytes.data(),320*4);
            if(!success) error=captured.error.empty() ? "backbuffer PNG capture failed" : captured.error;
        });
        FlushRenderingCommands();
        loop.Exit();
        const auto validation = app.VulkanValidationMessageCount();
        std::printf("[RHI cube compare] success=%d validation=%u %s\n", success ? 1 : 0, validation, error.c_str());
        return success && validation == 0 ? 0 : 1;
    } catch (const std::exception& e) { std::fprintf(stderr, "[RHI cube compare] %s\n", e.what()); loop.Exit(); return 1; }
}

static float GBufferHalfToFloat(std::uint16_t h) {
    const unsigned sign = h >> 15, exp = (h >> 10) & 31, frac = h & 1023;
    float value = exp == 0 ? std::ldexp(static_cast<float>(frac), -24) :
        exp == 31 ? (frac ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity()) :
        std::ldexp(static_cast<float>(1024 + frac), static_cast<int>(exp) - 25);
    return sign ? -value : value;
}

static bool WriteGBufferFiles(const std::string& directory, const std::vector<std::vector<std::uint8_t>>& data, std::string& error) {
    constexpr int width = 320, height = 240;
    if (data.size() != 9) { error = "attachment count mismatch"; return false; }
    std::filesystem::create_directories(std::filesystem::u8path(directory));
    for (int a = 0; a < 9; ++a) {
        const int channels = a == 5 ? 2 : a == 8 ? 1 : 4;
        const int component = a == 6 || a == 7 ? 2 : 4;
        if (data[a].size() != static_cast<std::size_t>(width * height * channels * component)) { error = "attachment byte count mismatch"; return false; }
        const auto stem = std::filesystem::u8path(directory) / (a == 8 ? "depth" : "gbuffer" + std::to_string(a));
        std::ofstream out(std::filesystem::path(stem.wstring() + L".bin"), std::ios::binary);
        out.write(reinterpret_cast<const char*>(data[a].data()), static_cast<std::streamsize>(data[a].size()));
        if (!out) { error = "binary output failed"; return false; }
        std::vector<unsigned char> pixels(width * height * 3);
        for (int p = 0; p < width * height; ++p) for (int c = 0; c < 3; ++c) {
            float value = 0;
            const auto offset = static_cast<std::size_t>((p * channels + std::min(c, channels - 1)) * component);
            if (a == 5) { std::uint32_t id; std::memcpy(&id, data[a].data() + offset, 4); value = static_cast<float>((id * 53u) & 255u) / 255.0f; }
            else if (component == 2) { std::uint16_t h; std::memcpy(&h, data[a].data() + offset, 2); value = GBufferHalfToFloat(h); }
            else std::memcpy(&value, data[a].data() + offset, 4);
            if (a == 1 || a == 2) value = value * .5f + .5f;
            if (!std::isfinite(value)) value = 0;
            pixels[p * 3 + c] = static_cast<unsigned char>(std::clamp(value, 0.0f, 1.0f) * 255.0f + .5f);
        }
        if (!stbi_write_png((stem.u8string() + ".png").c_str(), width, height, 3, pixels.data(), width * 3)) { error = "PNG output failed"; return false; }
    }
    return true;
}


// A non-uniform grid puts a short and a long patch against each shared edge.
static std::unique_ptr<UMesh> TessellationPlane() {
    auto mesh = std::make_unique<UMesh>();
    for (float z : {-3.f, -.4f, .35f, 2.f, 3.f})
        for (float x : {-2.5f, -1.f, -.75f, 1.6f, 2.5f})
            mesh->vertices.push_back({{x,0,z}, {0,1,0}, {(x+2.5f)/5.f, (z+3.f)/6.f}});
    for (unsigned z=0; z<4; ++z) for (unsigned x=0; x<4; ++x) {
        const unsigned i=z*5+x;
        mesh->indices.insert(mesh->indices.end(), {i,i+6,i+1,i,i+5,i+6});
    }
    mesh->GenerateTangents();
    mesh->FinalizeGeometry();
    return mesh;
}

static FResolvedRenderMaterial CheckerHeight(Material& source, float magnitude, int cell = 16) {
    source.bTessellation = true;
    source.displacementMagnitude = magnitude;
    auto& height = source.displacementPixels;
    height.width = height.height = 128;
    height.channels = 1;
    height.data.resize(128*128);
    for (int y=0; y<128; ++y) for (int x=0; x<128; ++x)
        height.data[y*128+x] = ((x/cell + y/cell) & 1) ? 255 : 0;
    source.MarkRuntimeDirty();
    return ResolveRenderMaterial(source);
}

static void CheckTessellationPlane(const FRenderCamera& camera,
                                   const std::vector<std::vector<std::uint8_t>>& data, bool mip) {
    int interior = 0, cracks = 0, holes = 0, displaced = 0;
    for (int y=0; y<240; ++y) for (int x=0; x<320; ++x) {
        const int p = y*320+x;
        float depth, height;
        unsigned id;
        std::memcpy(&depth, data[8].data()+4*p, 4);
        std::memcpy(&height, data[0].data()+16*p+4, 4);
        std::memcpy(&id, data[5].data()+8*p, 4);
        // Compare the PrePass against the BasePass over the whole silhouette.
        if (depth < 1.f && id != 1) ++holes;
        // Intersect both displacement extremes. Every intermediate surface
        // must cover this pixel regardless of the shape of the outside rim.
        const auto ray = camera.right * ((x+.5f-160.f)*1.3f/320.f)
                       + camera.up * ((119.5f-y)*.975f/240.f) - camera.backward;
        const auto inside = [&](float h) {
            const auto q = camera.eye + ray*((h-camera.eye.y)/ray.y);
            return ray.y < 0 && std::abs(q.x)<2.49f && std::abs(q.z)<2.99f;
        };
        if (!inside(-.04f) || !inside(.04f)) continue;
        ++interior;
        if (!(depth < 1.f)) ++cracks;
        if (std::abs(height) > .012f) ++displaced;
    }
    std::printf("[Tessellation] interior=%d cracks=%d equal-depth-holes=%d displaced=%d mip=%d\n",
                interior, cracks, holes, displaced, int(mip));
    if (interior < 10000 || cracks || holes || (mip ? displaced > interior/8 : displaced < interior/3))
        throw std::runtime_error("tessellation silhouette, depth equality or displacement mismatch");
}

static void CheckDisplacedCube(const glm::mat4& model, const std::vector<std::vector<std::uint8_t>>& data) {
    // An inner box excludes the moving silhouette, including the most
    // negative height. Ray-test the box independently of raster coverage.
    const auto inverse = glm::inverse(model);
    const glm::vec3 origin(inverse * glm::vec4(0,0,0,1));
    int interior = 0, cracks = 0, holes = 0;
    for (int y=0; y<240; ++y) for (int x=0; x<320; ++x) {
        const glm::vec3 ray(inverse * glm::vec4((x+.5f-160.f)*1.3f/320.f,
                                                (119.5f-y)*.975f/240.f,-1,0));
        float depth;
        unsigned id;
        std::memcpy(&depth, data[8].data()+4*(y*320+x), 4);
        std::memcpy(&id, data[5].data()+8*(y*320+x), 4);
        // Equal-depth must match across the entire displaced silhouette.
        if (depth < 1.f && id != 1) ++holes;
        // Half-extent 1.25, inward displacement <= 0.2 / minScale(0.85).
        const auto a = (glm::vec3(-1.f)-origin)/ray;
        const auto b = (glm::vec3( 1.f)-origin)/ray;
        const auto lo = glm::min(a,b), hi = glm::max(a,b);
        if (std::max({lo.x,lo.y,lo.z}) >= std::min({hi.x,hi.y,hi.z})) continue;
        ++interior;
        if (depth >= 1.f || id != 1) ++cracks;
    }
    std::printf("[Tessellation cube] interior=%d background=%d holes=%d\n",interior,cracks,holes);
    if (interior < 10000 || cracks || holes) throw std::runtime_error("split-normal cube leaked background");
}

// Eight OBJ faces meet at two poles, with distinct UV charts on either
// side of each seam. The two atlas halves carry the same smooth relief.
static std::unique_ptr<UMesh> SeamOctahedron(const std::string& output) {
    const auto dir = std::filesystem::u8path(output);
    std::filesystem::create_directories(dir);
    const auto file = dir/"poles.obj";
    std::ofstream obj(file);
    const glm::vec3 axes[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for (const auto& n : axes) {
        obj << "v " << 1.8f*n.x << ' ' << 1.8f*n.y << ' ' << 1.8f*n.z << '\n';
        obj << "vn " << n.x << ' ' << n.y << ' ' << n.z << '\n';
    }
    for (int f=0; f<8; ++f) {
        const bool flip = ((f&1) != 0) ^ ((f&2) != 0) ^ ((f&4) != 0);
        const float u = flip ? .5f : 0.f;
        obj << "vt " << u+.5f << " 0\nvt " << u << " 0\nvt " << u << " 1\n";
        const int v[] = {1+(f&1),3+((f>>1)&1),5+((f>>2)&1)};
        obj << "f";
        for (int i=0; i<3; ++i) {
            const int j = flip ? 2-i : i;
            obj << ' ' << v[j] << '/' << 3*f+j+1 << '/' << v[j];
        }
        obj << '\n';
    }
    obj.close();
    std::unique_ptr<UMesh> mesh(UObjImporter::Load(file.string().c_str()));
    if (!mesh || mesh->vertices.size()!=24) throw std::runtime_error("OBJ seam fixture failed");
    return mesh;
}

static float ChartHeight(float u, float v) {
    return std::cos(6.2831853f*u)*std::cos(6.2831853f*v);
}

// With welded radial normals, project each fragment back to the original
// face. This measures actual displacement, independently of its shading UV.
static void CheckPatchSurface(const glm::mat4& model, const std::vector<std::vector<std::uint8_t>>& data,
                              bool obj, bool wall, int frame) {
    const auto inv = glm::inverse(model);
    int wallPixels=0, background=0, tested=0, boundary=0;
    std::vector<unsigned char> empty(320*240);
    std::vector<int> exterior;
    float peak=0;
    for (int y=0; y<240; ++y) for (int x=0; x<320; ++x) {
        const int p=y*320+x;
        unsigned id;
        float depth;
        std::memcpy(&id, data[5].data()+p*8, 4);
        std::memcpy(&depth, data[8].data()+p*4, 4);
        // These projected discs are inside the inscribed sphere even at
        // minimum height. Include the entire prepass mask for depth equality.
        const float radius = wall ? 68.f : obj ? 43.f : 54.f;
        if (id!=1) {
            if (x==0 || y==0 || x==319 || y==239) exterior.push_back(p);
            else empty[p]=1;
        }
        if ((depth<1.f) != (id==1) ||
            (id!=1 && std::hypot(x-159.5f,y-119.5f)<radius)) ++background;
        if (id!=1) continue;
        glm::vec3 world;
        std::memcpy(&world, data[0].data()+p*16, 12);
        const glm::vec3 q(inv*glm::vec4(world,1));
        const float r = glm::length(q);
        if (wall) {
            // Outside the base sphere on its right silhouette, exclude
            // both flat plateaus so only the moving step wall can pass.
            if (x>=239 && std::abs(q.y)<.45f && r>1.58f && r<2.02f) ++wallPixels;
            continue;
        }
        const auto a=glm::abs(q);
        const float scale = obj ? 1.8f/(a.x+a.y+a.z) : 1.25f/std::max({a.x,a.y,a.z});
        const auto base = scale*a;
        float u, v;
        if (obj) {
            u=base.x/1.8f; v=base.z/1.8f;
            if (std::min({base.x,base.y,base.z}) < .05f) ++boundary;
        } else {
            // Each rotation presents one of the six faces head on.
            const int face = frame/2;
            u=.5f+base[(face+1)%3]/2.5f;
            v=.5f+base[(face+2)%3]/2.5f;
            if (std::abs(u-v)<.012f) ++boundary;
        }
        const float predicted = .12f * ChartHeight(u,v);
        const float error = std::abs(r*(1.f-scale)-predicted);
        peak = std::max(peak,error);
        ++tested;
    }
    // Catch enclosed cracks outside the analytic disc, including at the poles.
    while (!exterior.empty()) {
        const int p=exterior.back();
        exterior.pop_back();
        for (int y=std::max(0,p/320-1); y<=std::min(239,p/320+1); ++y)
            for (int x=std::max(0,p%320-1); x<=std::min(319,p%320+1); ++x) {
                const int n=y*320+x;
                if (empty[n]) { empty[n]=0; exterior.push_back(n); }
            }
    }
    background += static_cast<int>(std::count(empty.begin(),empty.end(),1));
    std::printf("[Tessellation surface] frame=%d wall=%d tested=%d boundary=%d peak=%.5f background=%d\n",
                frame,wallPixels,tested,boundary,peak,background);
    if (background || (wall && wallPixels<20) || (!wall && (tested<3000 || boundary<100 || peak>(obj ? .035f : .015f))))
        throw std::runtime_error("silhouette wall, coverage or UV chart height mismatch");
}

static int RunRHIGBufferCompare(int argc, char** argv) {
    int sceneNumber = 0; bool threaded = true, mapProbe = false;
    bool wall = false, chart = false, obj = false;
    bool tessProbe = false, mipProbe = false, tessSphere = false, tessCube = false, tessMap = false, tessOff = false;
    std::string output, deviceName;
    for (int i = 2; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg.rfind("--scene=", 0) == 0) sceneNumber = std::atoi(arg.c_str() + 8);
        else if (arg.rfind("--output-dir=", 0) == 0) output = arg.substr(13);
        else if (arg.rfind("--device=", 0) == 0) deviceName = arg.substr(9);
        else if (arg == "--map-probe") mapProbe = true;
        else if (arg == "--tess-off") tessOff = true;
        else if (arg == "--tess-map") mapProbe = tessMap = true;
        else if (arg == "--tess-plane") tessProbe = true;
        else if (arg == "--tess-mip") tessProbe = mipProbe = true;
        else if (arg == "--tess-wall") wall = true;
        else if (arg == "--tess-chart") chart = true;
        else if (arg == "--tess-obj") obj = true;
        else if (arg == "--tess-cube") tessCube = true;
        else if (arg == "--tess-sphere") tessSphere = true;
        else if (arg == "--thread=0") threaded = false;
        else if (arg == "--thread=1") threaded = true;
        else { std::fprintf(stderr, "unknown G-buffer argument: %s\n", arg.c_str()); return 2; }
    }
    if (sceneNumber < 1 || sceneNumber > 3 || output.empty()) { std::fprintf(stderr, "G-buffer comparison requires scene 1..3 and output-dir\n"); return 2; }
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set(threaded ? "1" : "0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device", "", "Vulkan device")->Set(deviceName.c_str());
    const bool requestedVulkan = RequestedVulkan();
    FVulkanSmokeApp app;
    if (!app.Init(320, 240, "RHI G-buffer comparison")) { std::fprintf(stderr, "window initialization failed\n"); return 1; }
    if (requestedVulkan && app.RHIBackend() != ERHIBackend::Vulkan) {
        if (VulkanDeviceUnavailable(app)) { std::printf("SKIP: Vulkan backend unavailable\n"); return 0; }
        std::fprintf(stderr, "G-buffer comparison failed: Vulkan initialization fell back to OpenGL\n"); return 1;
    }
    FEngineLoop loop; bool started = false;
    try {
        if (loop.Init(app) != 0) throw std::runtime_error("engine initialization failed");
        started = true;
        if (const int status=CheckRequestedVulkan(app, requestedVulkan, &loop); status>=0) return status;
        auto cube = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
        FRenderScene scene; scene.camera.left = -.65f; scene.camera.rightPlane = .65f;
        scene.camera.bottom = -.4875f; scene.camera.top = .4875f;
        FResolvedRenderMaterial material; material.source = &cube->material; material.baseColor = glm::vec3(.6f, .3f, .15f);
        material.metallic = .35f;
        material.roughness = .3f;
        material.ao = .7f;
        material.microOcclusion = .42f;
        if (mapProbe) {
            auto& source = cube->material;
            source.texWidth = source.texHeight = 1; source.texChannels = 3;
            source.texData = {128, 128, 128};
            source.normalPixels.width = source.normalPixels.height = 1; source.normalPixels.channels = 3;
            source.normalPixels.data = {192, 128, 255};
            source.ormPixels.width = source.ormPixels.height = 1; source.ormPixels.channels = 3;
            source.ormPixels.data = {128, 64, 192};
            source.emissivePixels.width = source.emissivePixels.height = 1; source.emissivePixels.channels = 3;
            source.emissivePixels.data = {128, 128, 128};
            source.MarkRuntimeDirty(); material.runtimeRevision = source.RuntimeRevision(); material.emissive = glm::vec3(1.0f);
        }
        if (tessMap || tessOff) {
            auto& height = cube->material.displacementPixels;
            height.width = height.height = height.channels = 1;
            height.data = {128};
            material.bTessellation = tessMap;
        }
        if (wall || chart || obj) {
            if (sceneNumber!=1) throw std::runtime_error("patch surface tests require scene 1");
            if (wall) cube.reset(UMesh::GenerateSphere(1.5f,19,16));
            if (obj) cube = SeamOctahedron(output);
            if (chart) cube.reset(UMesh::GenerateCube(glm::vec3(1.25f)));
            auto& source = cube->material;
            source.wrapMode = EWrapMode::Clamp;
            source.displacementCenter = wall ? 0.f : .5f;
            CheckerHeight(source, wall ? .6f : .24f);
            for (int y=0; y<128; ++y) for (int x=0; x<128; ++x) {
                const float u=(x+.5f)/128.f, v=(y+.5f)/128.f;
                const float h = wall ? (u>.965f ? 1.f : 0.f) : .5f+.5f*ChartHeight(obj ? 2*u : u,v);
                source.displacementPixels.data[y*128+x]=static_cast<unsigned char>(h*255.f+.5f);
            }
            source.MarkRuntimeDirty();
            material=ResolveRenderMaterial(source);
        }
        if (tessProbe || tessSphere || tessCube) {
            if (sceneNumber != 1 || mapProbe) throw std::runtime_error("use a separate scene 1 tessellation probe");
            if (tessSphere) cube.reset(UMesh::GenerateSphere(1.6f, 16, 10));
            else if (tessCube) cube.reset(UMesh::GenerateCube(glm::vec3(1.25f)));
            else cube = TessellationPlane();
            material = CheckerHeight(cube->material, tessSphere || tessCube ? .4f : .08f, mipProbe ? 1 : 16);
            if (tessProbe) {
                scene.camera.eye = {0,1.1f,4};
                scene.camera.backward = glm::normalize(scene.camera.eye);
                scene.camera.up = glm::cross(scene.camera.backward, scene.camera.right);
            }
        }
        const int count = sceneNumber == 2 ? 100 : sceneNumber == 3 ? 2 : 1;
        for (int i = 0; i < count; ++i) {
            FRenderMeshInstance instance; instance.mesh = cube.get();
            const float x = sceneNumber == 2 ? (i % 10 - 5) * .07f : sceneNumber == 3 ? (i ? .55f : -.55f) : 0.0f;
            const float y = sceneNumber == 2 ? (i / 10 - 5) * .07f : 0.0f;
            instance.modelTransform = glm::translate(glm::mat4(1), glm::vec3(x, y, -5.0f - i * .015f));
            if (tessProbe) instance.modelTransform = glm::mat4(1);
            if (tessCube) {
                auto m = glm::rotate(instance.modelTransform, 27.f, glm::vec3(1,0,0));
                m = glm::rotate(m, -37.f, glm::vec3(0,1,0));
                instance.modelTransform = glm::scale(m, glm::vec3(-.85f,1.1f,.95f));
            }
            if (sceneNumber == 3 && i == 0) instance.modelTransform = glm::scale(instance.modelTransform, glm::vec3(-.7f, .7f, .7f));
            instance.normalTransform = glm::transpose(glm::inverse(glm::mat3(instance.modelTransform)));
            instance.materialOverride = material;
            if (sceneNumber == 3 && i == 1) instance.materialOverride->twoSided = true;
            instance.materialOverrideIdentity = static_cast<std::uint32_t>(i + 1); instance.objectIdentity = static_cast<std::uint32_t>(i + 1);
            scene.meshes.push_back(std::move(instance));
        }
        bool success = false; std::string error; std::vector<std::vector<std::uint8_t>> attachments;
        SubmitRenderingCommand("RHIGBufferCompare", [&] {
            std::unique_ptr<FRHIDevice> gl;
            FRHIDevice* device = app.VulkanDevice();
            if (!device) { gl = CreateRHIDevice(ERHIBackend::OpenGL, app.ContextGeneration(), error); device = gl.get(); }
            if (!device) return;
            FSceneRenderer renderer(*device);
            const auto initial = scene.meshes[0].modelTransform;
            const int frames = wall ? 9 : chart ? 6 : obj ? 2 : 1;
            for (int frame=0; frame<frames; ++frame) {
                auto& item = scene.meshes[0];
                if (wall) item.modelTransform = glm::rotate(initial,float(frame-4),glm::vec3(0,1,0));
                if (chart) {
                    const float angles[] = {90,-90,90,-90,0,180};
                    const auto axis = frame/2==1 ? glm::vec3(1,0,0) : glm::vec3(0,1,0);
                    item.modelTransform = glm::rotate(initial,angles[frame],axis);
                }
                if (obj) item.modelTransform = glm::rotate(initial,frame ? -45.f : 45.f,glm::vec3(1,0,0));
                if (wall || chart || obj) item.normalTransform = glm::transpose(glm::inverse(glm::mat3(item.modelTransform)));
                if (app.VulkanDevice() && !app.VulkanDevice()->BeginFrame()) { error = "Vulkan frame unavailable"; success=false; break; }
                try {
                    success = renderer.RenderGBufferForComparison(scene, 320, 240, error);
                    if (success && sceneNumber == 2 && renderer.ComparisonGeometryUploads() != 1) { success = false; error = "shared mesh upload count is not one"; }
                } catch (const std::exception& e) { error = e.what(); success = false; }
                if (app.VulkanDevice()) { const float clear[4] = {0, 0, 0, 1}; app.VulkanDevice()->ClearAndPresent(clear); app.VulkanDevice()->WaitIdle(); }
                if (!success) break;
                try {
                    success = renderer.ReadGBufferForComparison(attachments, error);
                    if (success && (wall || chart || obj)) CheckPatchSurface(item.modelTransform, attachments, obj, wall, frame);
                } catch (const std::exception& e) { error = e.what(); success = false; }
                if (!success) break;
            }
            renderer.Shutdown();
            if (success && sceneNumber == 2) {
                const auto stats = renderer.Stats();
                std::printf("[RHI G-buffer shared mesh] base-draws=%llu instances=%llu\n",
                    static_cast<unsigned long long>(stats.hardwareDrawCalls),
                    static_cast<unsigned long long>(stats.instancesDrawn));
                if (stats.hardwareDrawCalls != 1 || stats.instancesDrawn != 100) {
                    success = false; error = "shared mesh BasePass instancing is not one draw of 100 instances";
                }
            }
        });
        FlushRenderingCommands();
        if (success && tessCube) CheckDisplacedCube(scene.meshes.front().modelTransform, attachments);
        if (success && tessProbe) CheckTessellationPlane(scene.camera, attachments, mipProbe);
        if (success && mapProbe) {
            if (!requestedVulkan || sceneNumber != 1) throw std::runtime_error("map probe requires Vulkan scene 1");
            const std::size_t pixel = 120 * 320 + 160;
            auto f32 = [&](int attachment, int component) {
                float value; std::memcpy(&value, attachments[attachment].data() + (pixel * 4 + component) * 4, 4); return value;
            };
            auto f16 = [&](int attachment, int component) {
                std::uint16_t value; std::memcpy(&value, attachments[attachment].data() + (pixel * 4 + component) * 2, 2); return GBufferHalfToFloat(value);
            };
            const float srgb = std::pow((128.f / 255.f + .055f) / 1.055f, 2.4f);
            const float tx = 129.f / 255.f, ty = 1.f / 255.f;
            const float normalLength = std::sqrt(tx*tx + ty*ty + 1.f);
            if (tessMap && std::abs(f32(0,2) - (-4.5f + 4.f*(128.f/255.f - .5f))) > .0001f)
                throw std::runtime_error("TES height is not linear or displacement defaults changed");
            if (std::abs(f32(2,0) + tx / normalLength) > .003f ||
                std::abs(f32(2,1) + ty / normalLength) > .003f ||
                std::abs(f32(2,2) - 1.f / normalLength) > .003f ||
                std::abs(f32(3,0) - .6f * srgb) > .003f ||
                std::abs(f32(3,3) - .3f * (64.f/255.f)) > .003f ||
                std::abs(f32(1,3) - .7f * (128.f/255.f)) > .003f ||
                std::abs(f32(4,0) - .35f * (192.f/255.f)) > .003f ||
                std::abs(f16(7,0) - srgb) > .003f)
                throw std::runtime_error("texture slot color space or ORM channel mismatch");
            std::printf("[Material map color space] PASS sRGB base/emissive, linear normal/ORM channels\n");
        }
        if (success) success = WriteGBufferFiles(output, attachments, error);
        loop.Exit(); started = false;
        const auto validation = app.VulkanValidationMessageCount();
        if (validation) { success = false; error = "Vulkan validation messages"; }
        std::printf("[RHI G-buffer comparison] %s validation=%u %s\n", success ? "PASS" : "FAIL", validation, error.c_str());
        return success ? 0 : 1;
    } catch (const std::exception& e) {
        if (!started && requestedVulkan && VulkanDeviceUnavailable(app)) { std::printf("SKIP: %s\n", e.what()); try { loop.Exit(); } catch (...) {} return 0; }
        std::fprintf(stderr, "G-buffer comparison failed: %s\n", e.what());
        if (started) try { loop.Exit(); } catch (...) {} return 1;
    }
}

static int RunVulkanSmoke(int argc, char** argv) {
    std::string capture, device;
    bool threaded = true;
    for (int i = 2; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg.rfind("--vk-capture=", 0) == 0) capture = arg.substr(13);
        else if (arg.rfind("--capture=", 0) == 0) capture = arg.substr(10);
        else if (arg.rfind("--device=", 0) == 0) device = arg.substr(9);
        else if (arg == "--thread=0") threaded = false;
    }
    if (capture.empty()) { std::fprintf(stderr, "missing --capture\n"); return 2; }
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set(threaded ? "1" : "0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device", "", "Vulkan device")->Set(device.c_str());
    FVulkanSmokeApp app;
    if (!app.Init(640, 480, "Vulkan smoke")) return 1;
    if (const int status=CheckRequestedVulkan(app, true); status>=0) return status;
    FEngineLoop loop;
    try {
        if (loop.Init(app) != 0) return 1;
        if (const int status=CheckRequestedVulkan(app, true, &loop); status>=0) return status;
        std::shared_ptr<Engine::FScreenshotResult> screenshot;
        for (int frame = 0; frame < 120; ++frame) {
            if (frame == 20) glfwSetWindowSize(app.Window(), 800, 600);
            if (frame == 40) glfwSetWindowSize(app.Window(), 512, 384);
            if (frame == 60) glfwSetWindowSize(app.Window(), 640, 480);
            if (frame == 80) glfwIconifyWindow(app.Window());
            if (frame == 85) glfwRestoreWindow(app.Window());
            if(frame==119) screenshot=app.RequestScreenshot(capture);
            loop.Tick();
            if (frame == 81) std::printf("[Vulkan smoke] iconified=%d\n", glfwGetWindowAttrib(app.Window(), GLFW_ICONIFIED));
            if (frame == 86) std::printf("[Vulkan smoke] restored=%d\n", !glfwGetWindowAttrib(app.Window(), GLFW_ICONIFIED));
        }
        std::string error; bool captured = app.FlushScreenshots(screenshot,error);
        const auto skipped = app.VulkanMinimizedFrameCount();
        loop.Exit();
        const auto warnings = app.VulkanValidationMessageCount();
        std::printf("[Vulkan smoke] minimized-skips=%u\n", skipped);
        std::printf("[Vulkan smoke] frames=120 validation=%u capture=%s\n", warnings, captured ? "ok" : error.c_str());
        return captured && warnings == 0 && skipped > 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[Vulkan smoke] %s\n", e.what());
        loop.Exit(); return 1;
    }
}


class FSmokeHUD final : public UWidget {
public:
    FSmokeHUD() {
        if (!atlas_.AddFont("Content/Engine/Fonts/Inter-Regular.ttf"))
            throw std::runtime_error("Missing widget font");
        atlas_.SetPixelSize(34);
        heart_ = images_.Acquire("Content/Engine/Textures/WidgetHeart.tga");
        if (!heart_) throw std::runtime_error("Missing widget image");
    }
    void Paint(FWidgetDrawList& list) const override {
        using E = FWidgetDrawElement;
        const auto rgb = [](int r, int g, int b) { return glm::vec4(float(r),float(g),float(b),255.f) / 255.f; };
        const auto mint = rgb(72,232,184), track = rgb(46,66,86), white = rgb(245,251,255);
        auto add = [&](E::Kind kind, float x, float y, float w, float h, glm::vec4 tint) -> E& {
            auto& e = list.elements.emplace_back();
            e.kind = kind; e.pos = {x,y}; e.size = {w,h}; e.color = tint;
            return e;
        };
        add(E::Rect,24,24,264,96,rgb(17,30,48)).radii = glm::vec4(20);
        // Either empty intersection leaking would turn the panel probe at (118,68) red.
        for (auto clip : {glm::vec4(0), glm::vec4(120,60,110,80)}) {
            auto& hidden = add(E::Rect,110,60,14,16,rgb(255,0,0));
            hidden.clipEnabled = true;
            hidden.clip = clip;
        }
        add(E::Circle,48,48,48,48,rgb(30,117,105));
        for (float fill : {1.f, 0.65f}) {
            auto& ring = add(E::Ring,38,38,68,68,fill == 1.f ? track : mint);
            ring.ringInner = 28;
            ring.ringFill = fill;
        }
        add(E::Rect,126,84,138,8,track).radii = glm::vec4(4);
        add(E::Rect,126,84,103.5f,8,mint).radii = glm::vec4(4);
        images_.Bind(list, heart_);
        add(E::Image,59,62,26,22,white).texture = heart_;
        float x = 125;
        const size_t firstGlyph = list.elements.size();
        // Add the digits after the first upload to exercise incremental atlas updates.
        for (unsigned char c : std::string(firstPaint_ ? "HP" : "HP 75")) {
            const auto* g = atlas_.Find(c);
            if (!g) {
                add(E::Rect,x,49,14,21,white).borderWidth = 1;
                x += 16;
                continue;
            }
            if (g->size.x > 0)
                add(E::Glyph,std::round(x)+g->bearing.x,71+g->bearing.y,g->size.x,g->size.y,white).uv = g->uv;
            x += g->advance;
        }
        firstPaint_ = false;
        const auto page = atlas_.Bind(list);
        for (size_t i = firstGlyph; i < list.elements.size(); ++i)
            if (list.elements[i].kind == E::Glyph) list.elements[i].texture = page;
    }
private:
    mutable bool firstPaint_ = true;
    mutable FWidgetFontAtlas atlas_;
    FWidgetTextureCache images_;
    uint32_t heart_ = 0;
};

class FVulkanGameSmokeApp final : public GameEngine {
public:
    FVulkanGameSmokeApp(std::string world, bool hud) : GameEngine(std::move(world)), hud_(hud) {}
    bool UIProbesPassed() const { return viewportPixels_ == 2 && cleared_; }

    void OnStartup() override {
        GameEngine::OnStartup();
        if (!hud_ || !VulkanDevice()) return;
        viewportRenderer_.SetDevice(*VulkanDevice());
        viewportRenderer_.Init();
        viewport_ = FRenderTarget::TextureViewport(*VulkanDevice(), 320, 240, ContextGeneration());
        if (!viewport_.IsValid()) throw std::runtime_error("UI viewport allocation failed");
    }
    void Render() override {
        if (!hud_ || !VulkanDevice()) return GameEngine::Render();
        const int frame = probeFrame_++;
        if (frame == 2) {
            // Simulate a scene that never stored the swapchain image. Probe outside the HUD.
            SubmitRenderingCommand("CheckUIClear", [this] {
                VulkanDevice()->RequestBackbufferReadback([this](FRHIReadbackResult&& r) {
                    cleared_ = r.ok && r.bytes.size() >= 4 && std::abs(r.bytes[0]-13) <= 1 &&
                               std::abs(r.bytes[1]-38) <= 1 && std::abs(r.bytes[2]-77) <= 1;
                });
            });
            return;
        }
        GameEngine::Render();
        if (frame > 1) return;
        // PIE's texture target at half resolution, through both post-processing graphs.
        FRenderQuality quality{};
        quality.features.rayTracing = false;
        if (!viewportRenderer_.Render(*World(), World()->GetCamera(), viewport_, quality.features, quality,
                RayTracingBackendSelection(), ContextGeneration(), nullptr, frame ? 0 : 2, WidgetApp().TakeDrawList()))
            throw std::runtime_error("UI viewport render failed");
        SubmitRenderingCommand("CheckUIViewport", [this] {
            VulkanDevice()->ReadbackTextureRegion(*viewport_.ColorResource(), 59, 34, 1, 1, [this](FRHIReadbackResult&& r) {
                if (r.ok && r.bytes.size() == 3 && std::abs(r.bytes[0]-17) <= 2 &&
                    std::abs(r.bytes[1]-30) <= 2 && std::abs(r.bytes[2]-48) <= 2) ++viewportPixels_;
            });
        });
    }
    void OnShutdown() override {
        if (hud_ && VulkanDevice()) {
            SubmitRenderingCommand("ReleaseUIViewport", [this] { VulkanDevice()->FlushReadbacks(); viewport_.Release(); });
            FlushRenderingCommands();
            viewportRenderer_.Shutdown();
        }
        GameEngine::OnShutdown();
    }
    bool ExpectsDeferredLighting() const {
        const auto profile = FRenderQualityCVars::Read("Game");
        const auto resolved = ResolveRenderFeatures(profile.features, profile.shadingModel, std::nullopt,
                                                    World()->GetScene().renderOverrides);
        return !profile.depthView && IsDeferredShading(static_cast<ERenderShadingModel>(resolved.shadingModel));
    }
    GLFWwindow* Window() const { return window_; }
private:
    bool hud_, cleared_ = false;
    int probeFrame_ = 0, viewportPixels_ = 0;
    FSceneRenderer viewportRenderer_;
    FRenderTarget viewport_;
};
static int RunVulkanGameSmoke(const std::string& world, int argc, char** argv) {
    bool hud = false;
    std::string capture,deviceName; bool threaded=true;
    for(int i=3;i<argc;++i) {
        const std::string arg(argv[i]);
        if(arg.rfind("--vk-capture=",0)==0) capture=arg.substr(13);
        else if(arg.rfind("--capture=",0)==0) capture=arg.substr(10);
        else if(arg.rfind("--device=",0)==0) deviceName=arg.substr(9);
        else if(arg=="--thread=0") threaded=false;
        else if(arg=="--vk-game-ui-smoke") hud = true;
        else if(arg=="--thread=1" || arg=="--vk-game-smoke") {}
        else { std::fprintf(stderr,"unknown game smoke argument: %s\n",arg.c_str()); return 2; }
    }
    if(capture.empty()) { std::fprintf(stderr,"game smoke requires --capture\n"); return 2; }
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread",1,"Render thread mode")->Set(threaded ? "1":"0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device","","Vulkan device")->Set(deviceName.c_str());
    FVulkanGameSmokeApp app(world, hud);
    if(!app.Init(640,480,"Vulkan game smoke")) return 1;
    if(app.RHIBackend()!=ERHIBackend::Vulkan) {
        if (VulkanDeviceUnavailable(app)) { std::printf("SKIP: Vulkan backend unavailable\n"); return 0; }
        std::fprintf(stderr,"[Vulkan game smoke] Vulkan initialization fell back to OpenGL\n"); return 1;
    }
    FEngineLoop loop; bool started=false;
    try {
        if(loop.Init(app)!=0) return 1;
        started=true;
        if (const int status=CheckRequestedVulkan(app, true, &loop); status>=0) return status;
        if (hud) app.WidgetApp().AddToViewport(std::make_shared<FSmokeHUD>());
        std::shared_ptr<Engine::FScreenshotResult> screenshot;
        for(int frame=0;frame<120;++frame) {
            if(frame==20) glfwSetWindowSize(app.Window(),800,600);
            if(frame==60) glfwIconifyWindow(app.Window());
            if(frame==65) glfwRestoreWindow(app.Window());
            if(frame==119) screenshot=app.RequestScreenshot(capture);
            loop.Tick();
            if(frame==61) std::printf("[Vulkan game smoke] iconified=%d\n",glfwGetWindowAttrib(app.Window(),GLFW_ICONIFIED));
            if(frame==66) std::printf("[Vulkan game smoke] restored=%d\n",!glfwGetWindowAttrib(app.Window(),GLFW_ICONIFIED));
        }
        std::string error; const bool captured=app.FlushScreenshots(screenshot,error);
        const auto skipped=app.VulkanMinimizedFrameCount(); const auto stats=app.RendererStats();
        const bool deferred = app.ExpectsDeferredLighting();
        const bool rendered = stats.presentPasses > 0 && (stats.rasterLightingPasses > 0) == deferred;
        std::printf("[Vulkan game smoke] path=%s presentations=%llu\n",
                    deferred ? "deferred" : "forward", (unsigned long long)stats.presentPasses);
        bool reconstructionShadersAbsent=false;
        FWidgetRenderer::FStats ui;
        SubmitRenderingCommand("CheckRTOffShaders",[&] {
            ui = app.WidgetStats_RenderThread();
            auto* map=app.VulkanDevice()->GlobalShaderMap();
            reconstructionShadersAbsent=map && !map->IsCompiled(FRayAccumulateShader::StaticType()) &&
                !map->IsCompiled(FRayFilterShader::StaticType()) && !map->IsComputeCompiled("RayEffects") && !map->IsComputeCompiled("RayEffects", 1);
        });
        FlushRenderingCommands();
        loop.Exit(); const auto validation=app.VulkanValidationMessageCount();
        if (hud) std::printf("[Game UI] elements=%u batches=%u drawCalls=%u textures=%u viewportAndClear=%d\n",
                             ui.elements, ui.batches, ui.drawCalls, ui.textures, app.UIProbesPassed());
        const bool uiOK = hud ? ui.elements == 13 && ui.drawCalls == 3 && ui.batches == 3 &&
                                ui.textures == 2 && app.UIProbesPassed() : ui.drawCalls == 0;
        const bool ok=captured && skipped>0 && !validation && rendered && stats.rayFactoryCalls==0 && reconstructionShadersAbsent && uiOK;
        std::printf("[Vulkan game smoke] %s frames=120 minimized-skips=%u raster=%llu ray-factory=%llu validation=%u capture=%s\n",ok ? "PASS":"FAIL",skipped,(unsigned long long)stats.rasterLightingPasses,(unsigned long long)stats.rayFactoryCalls,validation,captured ? "ok":error.c_str());
        std::printf("[Vulkan game smoke] RT-off reconstruction shaders absent=%d\n",reconstructionShadersAbsent);
        return ok ? 0 : 1;
    } catch(const std::exception& e) {
        if (!started && VulkanDeviceUnavailable(app)) {
            std::printf("SKIP: %s\n",e.what()); try { loop.Exit(); } catch(...) {} return 0;
        }
        std::fprintf(stderr,"[Vulkan game smoke] %s\n",e.what()); try { loop.Exit(); } catch(...) {} return 1;
    }
}

// A normal-incidence metal sees a constant sky or an emissive cube behind the camera.
// No other light contributes, so the expected RGB is independent of the grid references.
template<class Render, class Read>
static void CheckPbrReflectionBlend(FSceneRenderFrame& frame, UMesh& cube, Render render, Read read)
{
    const glm::vec3 sky(.25f, .75f, .5f), traced(1.f, .125f, .25f);
    const glm::vec3 f0(.75f, .5f, .25f);
    auto& scene = frame.scene;
    scene.pointLights.clear();
    scene.environment = {};
    scene.environment.horizon = scene.environment.zenith = sky;
    scene.meshes.resize(2);
    scene.visibleMeshIndices = {0};
    for (unsigned i = 0; i < 2; ++i) {
        auto& instance = scene.meshes[i];
        instance.mesh = &cube;
        instance.modelTransform = glm::translate(glm::mat4(1), glm::vec3(0, 0, i ? 2.f : -3.f));
        auto& material = instance.materialOverride.emplace();
        material.baseColor = f0;
        material.metallic = 1.f;
        material.roughness = 1.f;
        material.emissive = i ? traced : glm::vec3(0.f);
        material.microOcclusion = i ? 0.f : .5f;
    }
    // At normal incidence the GGX integral is symmetric around the normal.
    // Integrate the two Schlick terms independently for the constant sky.
    const auto integrate = [](float roughness) {
        glm::vec2 brdf(0.f);
        constexpr int samples = 4096;
        const float r = std::max(roughness, .045f);
        for (int i = 0; i < samples; ++i) {
            const float u = (i + .5f) / samples;
            const float noH2 = (1.f - u) / (1.f + (r * r - 1.f) * u);
            const float noL = 2.f * noH2 - 1.f;
            const float g = glm::clamp(2.f * noL, 0.f, 1.f);
            const float grazing = std::pow(1.f - std::sqrt(noH2), 5.f);
            brdf += glm::vec2(1.f - grazing, grazing) * g / float(samples);
        }
        return brdf;
    };
    const glm::vec3 tracedSpecular = traced * f0 * .5f;
    frame.features = {};
    frame.features.shadows = frame.features.rayTracedShadows = false;
    frame.features.rayTracedGI = frame.features.rayTracedTranslucency = false;
    auto& primary = *scene.meshes[0].materialOverride;
    constexpr size_t center = 4 * (120 * 320 + 160);
    int roughMaxDelta = 0;
    for (float roughness : {0.f, .25f, .9f}) {
        primary.roughness = roughness;
        frame.features.rayTracing = false;
        render();
        const auto raster = read();
        frame.features.rayTracing = true;
        const auto brdf = integrate(roughness);
        const glm::vec3 iblSpecular = sky * (f0 * brdf.x + brdf.y) * .5f;
        const float smoothness = 1.f - roughness;
        for (float strength : {0.f, .25f, 1.f}) {
            frame.quality.reflStrength = strength;
            render();
            const auto rgba = read();
            if (strength == 0.f && rgba != raster)
                throw std::runtime_error("zero reflection strength differs from RT off");
            const float blend = strength * smoothness * smoothness;
            const auto mapped = ACESFitted(glm::mix(iblSpecular, tracedSpecular, blend));
            for (int c = 0; c < 3; ++c) {
                const float encoded = 1.055f * std::pow(mapped[c], 1.f / 2.4f) - .055f;
                const int expected = int(std::lround(255.f * encoded));
                const int actual = rgba[center + c];
                if (std::abs(actual - expected) > 1)
                    throw std::runtime_error("PBR reflection blend r=" + std::to_string(roughness) +
                        " s=" + std::to_string(strength) + " channel " + std::to_string(c) +
                        " expected " + std::to_string(expected) + " got " + std::to_string(actual));
                if (strength == 1.f && roughness == .9f)
                    roughMaxDelta = (std::max)(roughMaxDelta, std::abs(actual - int(raster[center + c])));
            }
        }
    }
    std::printf("[PBR blend] PASS s=0 matches RT off, r=0 fully traced, "
                "r=0.9 retains 99%% IBL (max center delta %d/255)\n", roughMaxDelta);

    // Black GI replaces a nonzero raster irradiance term on a diffuse-only surface.
    primary.metallic = primary.microOcclusion = 0.f;
    frame.features.rayTracedReflections = false;
    frame.features.rayTracing = false;
    render();
    const auto diffuse = read();
    frame.features.rayTracing = frame.features.rayTracedGI = true;
    frame.quality.giSamples = 1;
    frame.quality.giStrength = 0.f;
    render();
    const auto gi = read();
    if (diffuse[center] == 0 || gi[center] != 0 || gi[center + 1] != 0 || gi[center + 2] != 0)
        throw std::runtime_error("PBR GI must replace diffuse irradiance");
    std::printf("[PBR GI] PASS zero GI replaces diffuse irradiance\n");
}

template<class Render, class Read>
static void CheckPbrFurnace(FSceneRenderer& renderer, FSceneRenderFrame& frame, Render render, Read read)
{
    auto& scene = frame.scene;
    auto& primary = *scene.meshes[0].materialOverride;
    auto& reflected = *scene.meshes[1].materialOverride;
    primary = reflected = {};
    primary.baseColor = reflected.baseColor = glm::vec3(1.f);
    primary.roughness = reflected.roughness = 1.f;
    scene.environment.horizon = scene.environment.zenith = glm::vec3(1.f);
    frame.features.rayTracing = frame.features.rayTracedGI = false;
    frame.features.rayTracedReflections = true;
    frame.quality.reflStrength = 1.f;
    const auto check = [&](glm::vec3 linear, int tolerance, const char* label) {
        const auto rgba = read();
        const auto mapped = ACESFitted(linear);
        for (int c = 0; c < 3; ++c) {
            const float encoded = mapped[c] <= 0.0031308f ? 12.92f * mapped[c] :
                1.055f * std::pow(mapped[c], 1.f / 2.4f) - .055f;
            const int expected = int(std::lround(255.f * encoded));
            const int actual = rgba[4 * (120 * 320 + 160) + c];
            if (std::abs(actual - expected) > tolerance)
                throw std::runtime_error(std::string(label) + " expected " + std::to_string(expected) +
                                         " got " + std::to_string(actual));
        }
    };
    // Unit diffuse plus the small r=1 dielectric Fresnel term at normal incidence.
    for (float strength : {1.f, .25f, 0.f}) {
        frame.quality.ambientStrength = strength;
        render();
        check(glm::vec3(1.02f * strength), 2, "PBR white furnace raster");

        // A white, smooth mirror in front of the camera sees the rough white cube.
        primary.metallic = 1.f;
        primary.roughness = 0.f;
        frame.features.rayTracing = true;
        render();
        check(glm::vec3(1.02f * strength), 2, "PBR white furnace ray hit");
        frame.features.rayTracing = false;
        primary.metallic = 0.f;
        primary.roughness = 1.f;
    }
    std::printf("[PBR furnace] PASS white dielectric raster and ray hit at ambient strengths 1, .25 and 0\n");

    frame.quality.ambientStrength = 1.f;
    primary.metallic = 1.f;
    primary.roughness = 0.f;
    frame.features.rayTracing = true;
    reflected.baseColor = glm::vec3(0.f);
    reflected.roughness = .045f;
    reflected.specular = 1.f;
    render();
    check(glm::vec3(.08f), 3, "PBR secondary Specular 1");

    // The mirror sees no diffuse light from clear glass. Its color comes
    // from the secondary Fresnel and one reference distance of tinted sky.
    reflected.blendMode = EMaterialBlendMode::Translucent;
    reflected.rayTracedGlass = true;
    reflected.opacity = 0.f;
    reflected.refraction = 1.5f;
    reflected.transmittanceColor = {.125f, .25f, .5f};
    frame.features.rayTracedTranslucency = true;
    const auto identity = scene.meshes[1].materialOverrideIdentity;
    if (!identity) throw std::runtime_error("missing furnace material identity");
    scene.materialsByIdentity.resize(identity);
    scene.materialsByIdentity[identity - 1] = reflected;
    render();
    check(.04f + .96f * reflected.transmittanceColor, 2, "PBR secondary glass");
    std::printf("[PBR furnace] PASS secondary Specular 1 and tinted glass\n");
    scene.materialsByIdentity.clear();
    frame.features.rayTracedTranslucency = frame.features.rayTracing = false;
    primary.metallic = 0.f;
    primary.roughness = 1.f;
    reflected = primary;
    scene.environment.horizon = scene.environment.zenith = glm::vec3(.25f, .5f, .75f);
    renderer.InjectNextIBLBakeFailureForTesting();
    render();
    check(scene.environment.horizon, 1, "PBR unfiltered sky fallback");
    const auto failed = renderer.Stats();
    if (failed.iblFallbackReason != "Injected IBL bake failure")
        throw std::runtime_error("PBR IBL bake fallback diagnostic missing");
    render();
    check(scene.environment.horizon, 1, "PBR persistent unfiltered sky fallback");
    if (renderer.Stats().primaryResourceAllocations != failed.primaryResourceAllocations)
        throw std::runtime_error("PBR IBL fallback retried allocations for the same sky");

    primary.metallic = 1.f;
    primary.roughness = 0.f;
    frame.features.rayTracing = true;
    render();
    check(scene.environment.horizon, 1, "PBR unfiltered sky fallback at ray hit");
    const auto beforeRecovery = renderer.Stats();
    scene.environment.zenith *= 2.f;
    render();
    const auto recovered = renderer.Stats();
    if (!recovered.iblFallbackReason.empty())
        throw std::runtime_error("PBR IBL failed to retry for a changed sky");
    if (recovered.primaryResourceAllocations != beforeRecovery.primaryResourceAllocations + 2)
        throw std::runtime_error("PBR IBL cubemaps missing in the lighting allocation count");
    std::printf("[PBR IBL fallback] PASS raster and ray hit, diagnostic, recovery and resource counters\n");
}

// A mirror looks at a normal-mapped surface behind the camera. Both light
// positions are equidistant from each face; only the secondary hit's V tilt
// changes its direct diffuse response.
template<class Render, class Read>
static void CheckGreenUpRayHit(FSceneRenderFrame& frame, UMesh& cube,
                               const std::filesystem::path& output, Render render, Read read)
{
    Material source;
    source.normalPixels.width = source.normalPixels.height = 1;
    source.normalPixels.channels = 3; source.normalPixels.data = {128,192,255};
    source.MarkRuntimeDirty();
    FRenderScene scene;
    scene.shadingModel = ERenderShadingModel::Pbr;
    scene.camera.nearDistance=.1f; scene.camera.left=-.052f; scene.camera.rightPlane=.052f;
    scene.camera.bottom=-.039f; scene.camera.top=.039f;
    scene.environment.horizon = scene.environment.zenith = glm::vec3(0);
    for (int i=0;i<2;++i) {
        FRenderMeshInstance instance; instance.mesh=&cube; instance.shadingModel=scene.shadingModel;
        instance.modelTransform=glm::translate(glm::mat4(1),glm::vec3(0,0,i ? 2.f : -3.f));
        instance.normalTransform=glm::mat3(1); instance.objectIdentity=i+1; instance.materialOverrideIdentity=i+1;
        auto& material=instance.materialOverride.emplace();
        material.baseColor=glm::vec3(i ? .7f : 1.f); material.metallic=i ? 0.f : 1.f;
        material.roughness=i ? .8f : 0.f; material.microOcclusion=i ? 0.f : 1.f;
        if (i) { material.source=&source; material.runtimeRevision=source.RuntimeRevision(); }
        instance.rasterVisible=(i==0); scene.meshes.push_back(std::move(instance));
    }
    scene.visibleMeshIndices={0};
    scene.pointLights={{glm::vec3(0,-1,0),glm::vec3(3.f)}};
    frame.scene=scene; frame.features={}; frame.features.shadows=false;
    frame.features.rayTracing=true; frame.features.rayTracedShadows=false;
    frame.features.rayTracedGI=false; frame.features.rayTracedReflections=true;
    frame.features.rayTracedTranslucency=false; frame.quality.shadingModel=3;
    frame.quality.ambientStrength=0.f; frame.quality.reflStrength=1.f;
    render(); const auto topPixels=read();
    frame.scene.pointLights[0].worldPosition.y=1.f;
    render(); const auto bottomPixels=read();
    const std::size_t center=4u*(120u*320u+160u);
    const int top=topPixels[center], bottom=bottomPixels[center];
    if (top<=bottom+8) throw std::runtime_error("green-up secondary hit is not brighter from image top: " + std::to_string(top) + " vs " + std::to_string(bottom));
    if (!stbi_write_png((output/"green-up-ray-top.png").string().c_str(),320,240,4,topPixels.data(),320*4) ||
        !stbi_write_png((output/"green-up-ray-bottom.png").string().c_str(),320,240,4,bottomPixels.data(),320*4))
        throw std::runtime_error("green-up ray PNG write failed");
    std::printf("[Green-up ray hit] PASS top=%d bottom=%d\n",top,bottom);
}

static bool WriteGridHDRI(const std::filesystem::path& path)
{
    constexpr int width = 512, height = 256;
    std::vector<float> pixels(width * height * 3);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const float u = (x + .5f) / width;
        const float v = 1.f - (y + .5f) / height;
        glm::vec3 color = glm::mix(glm::vec3(.15f, .10f, .065f), glm::vec3(.28f, .54f, .95f), v);
        if (std::abs(u - .60f) < .085f && std::abs(v - .65f) < .09f) color += glm::vec3(4.5f, 5.5f, 7.f);
        if (std::abs(u - .15f) < .12f && std::abs(v - .48f) < .055f) color += glm::vec3(5.f, 2.5f, .85f);
        if (std::abs(u - .37f) < .035f && std::abs(v - .7f) < .18f) color += glm::vec3(1.5f, 1.5f, 1.5f);
        for (int c = 0; c < 3; ++c) pixels[(y * width + x) * 3 + c] = color[c];
    }
    return stbi_write_hdr(path.string().c_str(), width, height, 3, pixels.data()) != 0;
}

// The same three sheets and two opaque objects are viewed from both sides.
// Test premultiplied emission and Fresnel, then isolate each shadow map.
template<class Render, class Read>
static void CheckTranslucency(FSceneRenderFrame& frame, Render render, Read read)
{
    auto& scene = frame.scene;
    scene.environment.horizon = scene.environment.zenith = glm::vec3(0);
    scene.pointLights.clear();
    scene.directionalLights.clear();
    frame.quality.ambientStrength = 0.f;
    frame.features.shadows = false;
    frame.features.rayTracedReflections = false;
    for (int view : {1, -1, 0}) {
        const int side = view == 0 ? 1 : view;
        if (!view) {
            // Coplanar sheets require stable ties and would fail Less if an earlier sheet wrote depth.
            for (int i = 0; i < 3; ++i) scene.meshes[i].modelTransform = glm::mat4(1);
        }
        scene.camera.eye = {0, 6.f * side, 0};
        scene.camera.backward = {0, float(side), 0};
        scene.camera.up = {0, 0, -float(side)};
        render();
        const auto pixels = read();
        auto checkPixel = [&](int x, glm::vec3 linear, const char* label) {
            const auto mapped = ACESFitted(linear);
            for (int c = 0; c < 3; ++c) {
                const float v = mapped[c];
                const int expected = int(std::lround(255.f * (v <= .0031308f ? 12.92f*v :
                    1.055f * std::pow(v, 1.f/2.4f) - .055f)));
                const int actual = pixels[4*(320*120+x)+c];
                if (std::abs(actual - expected) > 2)
                    throw std::runtime_error(std::string(label) + " channel " + std::to_string(c) +
                        " expected " + std::to_string(expected) + " got " + std::to_string(actual));
            }
        };
        glm::vec3 composite(0);
        for (int i = -1; i <= 1; ++i) {
            const auto& sheet = *scene.meshes[1 + side*i].materialOverride;
            // The center ray is normal to the sheets to within a fraction of a degree.
            const float alpha = glm::mix(sheet.opacity, 1.f, sheet.Phong().ks.x);
            composite = sheet.emissive + composite * (1.f - alpha);
        }
        checkPixel(160, composite, "back-to-front alpha");
        checkPixel(side > 0 ? 98 : 222, scene.meshes[side > 0 ? 3 : 4].materialOverride->emissive,
                   "opaque occlusion");
    }

    scene.camera.eye = {0,6,0}; scene.camera.backward = {0,1,0}; scene.camera.up = {0,0,-1};
    frame.features.shadows = true;
    scene.meshes = {scene.meshes[1], scene.meshes[3]};
    scene.visibleMeshIndices = {0};
    auto& sheet = *scene.meshes[0].materialOverride;
    sheet.emissive = glm::vec3(0);
    sheet.baseColor = glm::vec3(.8f);
    auto& blocker = scene.meshes[1];
    blocker.modelTransform = glm::translate(glm::mat4(1), glm::vec3(0,2,0));
    blocker.rasterVisible = false;
    for (bool point : {false, true}) {
        if (point) {
            scene.directionalLights.clear();
            scene.pointLights = {{{0,4,0}, glm::vec3(24)}};
        } else scene.directionalLights = {{{0,-1,0},glm::vec3(1),true}};
        const auto center = [&] { render(); return int(read()[4*(120*320+160)]); };
        frame.features.shadows = true;
        const int shadowed = center();
        frame.features.shadows = false;
        const int lit = center();
        if (lit < 65 || shadowed > 5)
            throw std::runtime_error(std::string(point ? "point" : "sun") +
                " translucent receiver lit=" + std::to_string(lit) + " blocked=" + std::to_string(shadowed));
        std::printf("[Translucency] %s lit=%d blocked=%d\n", point ? "point" : "sun", lit, shadowed);
    }
    // With a head-on point light and black diffuse the specular peak must
    // survive even at zero opacity, in both shading permutations.
    sheet.baseColor = glm::vec3(0);
    sheet.opacity = 0.f;
    const auto centerRed = [&] { render(); return int(read()[4*(120*320+160)]); };
    const int highlight = centerRed();
    sheet.specular = 0.f;
    const int dark = centerRed();
    sheet.specular = 1.f;
    const int bright = centerRed();
    sheet.specular = .5f;
    std::printf("[Translucency] Specular 0/.5/1 red=%d/%d/%d\n", dark, highlight, bright);
    if (dark > 2 || bright <= highlight + 5)
        throw std::runtime_error("translucency lost per-instance Specular");
    sheet.opacity = .8f;
    if (highlight < 30 || std::abs(highlight - centerRed()) > 1)
        throw std::runtime_error("translucent highlight depends on opacity");
    sheet.baseColor = glm::vec3(.8f);
    if (frame.features.rayTracing) {
        // Look through a zero-opacity surface at an opaque receiver. It must
        // neither claim primary depth nor intercept a secondary shadow ray.
        frame.features.shadows = true;
        sheet.opacity = 1.f;
        sheet.bTessellation = false;
        blocker.rasterVisible = true;
        blocker.materialOverride->blendMode = EMaterialBlendMode::Translucent;
        blocker.materialOverride->opacity = 0.f;
        blocker.materialOverride->specular = 0.f;
        blocker.materialOverride->emissive = glm::vec3(0);
        scene.visibleMeshIndices.push_back(1);
        render();
        const auto through = read();
        scene.meshes.pop_back();
        scene.visibleMeshIndices.pop_back();
        render();
        const auto clear = read();
        const auto center = 4 * (120 * 320 + 160);
        if (clear[center] < 65 || std::abs(int(through[center]) - int(clear[center])) > 1)
            throw std::runtime_error("zero-opacity object intercepted primary or shadow rays");
    }
    std::printf("[Translucency] PASS CPU blend both sides and ties, opaque occlusion, sun and point shadows\n");
}

template<class Render, class Read>
static void CheckGlassOpacity(FSceneRenderFrame& frame, Render render, Read read,
                              const std::vector<std::uint8_t>& clear)
{
    auto& material = *frame.scene.meshes.front().materialOverride;
    const auto capture = [&](float opacity) {
        material.opacity = opacity;
        frame.scene.materialsByIdentity.front() = material;
        render();
        return read();
    };
    const auto mixed = capture(.5f);
    const auto opaque = capture(1.f);
    frame.features.rayTracing = false;
    const auto raster = capture(1.f);
    int maxDelta = 0;
    for (size_t i = 0; i < opaque.size(); ++i)
        maxDelta = std::max(maxDelta, std::abs(int(opaque[i]) - int(raster[i])));
    if (maxDelta > 1) throw std::runtime_error("opacity 1 lost raster IBL");

    // Undo the display transform at the unsaturated center pixel. The
    // midpoint is a linear radiance mix, not a mean of encoded bytes.
    const auto linear = [](int byte) {
        const float f = byte / 255.f;
        const float y = f <= .04045f ? f / 12.92f : std::pow((f + .055f) / 1.055f, 2.4f);
        const float a = 2.51f - 2.43f*y, b = .03f - .59f*y;
        return (std::sqrt(b*b + 4.f*a*.14f*y) - b) / (2.f*a);
    };
    float separation = 0.f;
    for (size_t c = 0; c < 3; ++c) {
        const auto i = 4 * (120 * 320 + 160) + c;
        const float a = linear(clear[i]), b = linear(opaque[i]);
        separation = std::max(separation, std::abs(a - b));
        if (std::abs(linear(mixed[i]) - .5f * (a + b)) > .003f)
            throw std::runtime_error("incorrect linear glass opacity mix");
    }
    if (separation < .02f) throw std::runtime_error("glass opacity endpoints indistinguishable");

    // The fully opaque endpoint must also use the standard traced-reflection
    // weight, including the complementary IBL share.
    frame.features.rayTracing = frame.features.rayTracedReflections = true;
    frame.quality.reflStrength = 1.f;
    const auto traced = capture(1.f);
    material.rayTracedGlass = false;
    material.blendMode = EMaterialBlendMode::Opaque;
    if (traced != capture(1.f) || traced == opaque)
        throw std::runtime_error("opacity 1 differs from ordinary traced PBR");
    std::printf("[Glass] PASS opacity 0/.5/1, RT-off max delta %d, traced opaque identical\n", maxDelta);
}

static std::vector<glm::vec4> ReadRayTestTexture(FRHIDevice& device, FRHITexture* texture)
{
    if (!texture) throw std::runtime_error("missing ray test texture");
    FRHIReadbackResult result;
    device.ReadbackTexture(*texture, [&](FRHIReadbackResult&& r){ result = std::move(r); });
    device.FlushReadbacks();
    const size_t count = texture->Desc().width * texture->Desc().height;
    if (!result.ok || result.bytes.size() != count*8) throw std::runtime_error("ray test readback failed");
    std::vector<glm::vec4> pixels(count);
    for (size_t p=0; p<count; ++p) for (int c=0; c<4; ++c) {
        std::uint16_t value;
        std::memcpy(&value, result.bytes.data() + 8*p + 2*c, 2);
        pixels[p][c] = GBufferHalfToFloat(value);
        if (!std::isfinite(pixels[p][c])) throw std::runtime_error("non-finite ray sample");
    }
    return pixels;
}

// Isolate shader rejection from scene signature resets. The translated previous
// camera moves every lookup one pixel right, with a different failure per pixel.
static void CheckRayRejection(FVulkanDevice& device)
{
    constexpr int width = 10;
    const auto make = [&](ERHIPixelFormat format, const void* data) {
        FRHITextureDesc desc;
        desc.width=width; desc.height=1; desc.format=format;
        desc.renderTarget=!data; desc.initialData=data;
        auto t=device.CreateTexture(desc);
        if (!t) throw std::runtime_error("ray rejection fixture allocation failed");
        return t;
    };
    using V=glm::vec4;
    std::vector<V> pos, norm(width,V(0,0,1,0)), red(width,V(1,0,0,1)), blue(width,V(0,0,1,1));
    std::vector<glm::uvec2> ids(width,glm::uvec2(1,1));
    for (int i=0; i<width; ++i) pos.emplace_back((i+.5f)*2.f/width-1.f,0.f,.5f,1.f);
    const auto f=ERHIPixelFormat::RGBA16F;
    auto positions=make(ERHIPixelFormat::RGBA32F,pos.data()), normals=make(f,norm.data());
    blue[5].g=std::numeric_limits<float>::quiet_NaN();
    red[7].r=std::numeric_limits<float>::infinity();
    red[8].r=std::numeric_limits<float>::quiet_NaN();
    ids[8].x=0;
    auto current=make(f,blue.data()), history=make(f,red.data()), identity=make(ERHIPixelFormat::RG32UI,ids.data());
    ids[8].x=1;
    ids[2].x=2;                    // same depth and normal, different object
    norm[3]=V(1,0,0,0);            // same depth and ID, different normal
    std::vector<V> z(width,V(.5f));
    z[4].x=.6f;                    // same normal and ID, different depth
    auto prevID=make(ERHIPixelFormat::RG32UI,ids.data()), prevNormal=make(f,norm.data()), depth=make(f,z.data());
    // Two marked neighbours dominate the centre if negative alpha leaks.
    for (int i : {0,1,3,4}) red[i].a=-1;
    red[7].r=red[8].r=1;
    auto shadow=make(f,red.data()), accum=make(f,nullptr), filtered=make(f,nullptr);
    auto recovered=make(f,nullptr);
    blue[5].g=0;
    auto clean=make(f,blue.data());
    auto& map=*device.GlobalShaderMap();
    TShaderRef<FRayAccumulateShader> a(map);
    TShaderRef<FRayFilterShader> b(map);
    if (!a || !b || !device.BeginFrame()) throw std::runtime_error("ray test setup failed");
    auto cmd=device.CreateCommandList();
    const auto draw=[&](FRHITexture& target, auto& shader, const auto& params) {
        FRHIRenderPassDesc pass;
        pass.width=width; pass.height=1; pass.colors={{&target,ERHILoadOp::DontCare}};
        cmd->BeginRenderPass(pass);
        cmd->SetPipeline(shader.Pipeline());
        cmd->SetParameters(shader.Pipeline(),&params,shader.Layout());
        cmd->Draw(3);
        cmd->EndRenderPass();
        cmd->Transition(target,ERHIAccess::RenderTarget,ERHIAccess::ShaderRead);
    };
    FRayAccumulateShader::FParameters p;
    p.uCurrent=current.get(); p.uHistory=history.get(); p.uCurrentWeight=.25f;
    p.uReproject=1; p.uPrevViewProj[3][0]=2.f/width;
    p.uPositionCoverage=positions.get(); p.uShadingNormal=normals.get(); p.uIdentity=identity.get();
    p.uPrevDepth=depth.get(); p.uPrevNormal=prevNormal.get(); p.uPrevIdentity=prevID.get();
    draw(*accum,a,p);
    p.uCurrent=clean.get(); p.uHistory=accum.get(); p.uReproject=0;
    draw(*recovered,a,p);
    FRayFilterShader::FParameters q;
    q.uInput=shadow.get(); q.uDepth=depth.get(); q.uGeometricNormal=normals.get();
    q.uIdentity=identity.get(); q.uDirection={1,0}; q.uStep=1;
    draw(*filtered,b,q);
    cmd.reset();
    device.PresentRendered(); device.WaitIdle();
    const auto samples=ReadRayTestTexture(device,accum.get());
    const auto next=ReadRayTestTexture(device,recovered.get());
    for (int i=0;i<width;++i) {
        const float expected=(i==0 || i==4) ? .75f : 0.f;
        if (i==5) {
            if (samples[i]!=V(0) || next[i].b!=1.f) throw std::runtime_error("NaN history did not recover");
            continue;
        }
        if (samples[i].r!=expected || samples[i].b!=1.f-expected)
            throw std::runtime_error("history rejection at column "+std::to_string(i));
    }
    const auto mask=ReadRayTestTexture(device,filtered.get());
    std::printf("[Ray history] neighbour alpha=%.6f marker=%.6f\n",mask[2].a,mask[1].a);
    if (mask[2].a<.999f || mask[1].a!=-1) throw std::runtime_error("hard shadow marker leaked");
    std::puts("[Ray history] PASS motion, ID swap, normal, depth, off-screen, alpha");
}

template<class Render, class Read>
static void CheckMovingMirror(FSceneRenderer& renderer, FSceneRenderFrame& frame,
                              const std::filesystem::path& root, Render render, Read read)
{
    // The pane enables optical accumulation for the entire buffer. The red
    // emitter behind the camera is visible only through the mirror.
    auto& scene=frame.scene;
    scene.meshes.resize(3,scene.meshes.front());
    scene.visibleMeshIndices={0,1,2};
    scene.pointLights.clear();
    scene.environment.horizon=scene.environment.zenith=glm::vec3(.05f);
    scene.camera.eye=glm::vec3(0);
    scene.materialsByIdentity.clear();
    const auto box=[&](unsigned i, glm::vec3 position, glm::vec3 scale, FResolvedRenderMaterial m) {
        auto& item=scene.meshes[i];
        item.objectIdentity=item.materialOverrideIdentity=i+1;
        item.materialOverride=m;
        item.modelTransform=glm::scale(glm::translate(glm::mat4(1),position),scale);
        item.normalTransform=glm::transpose(glm::inverse(glm::mat3(item.modelTransform)));
        scene.materialsByIdentity.push_back(m);
    };
    FResolvedRenderMaterial mirror, emitter, glass;
    mirror.metallic=1.f; mirror.roughness=.045f;
    emitter.emissive={3.f,0,0};
    glass.rayTracedGlass=true; glass.roughness=.3f; glass.opacity=0;
    glass.blendMode=EMaterialBlendMode::Translucent;
    box(0,{0,0,-5},{7,5,.1f},mirror);
    box(1,{-.7f,0,2},{.6f,1,.5f},emitter);
    box(2,{1.7f,0,-3},{.45f,1,.15f},glass);
    frame.features.rayTracedGI=false;
    frame.features.rayTracedReflections=frame.features.rayTracedTranslucency=true;
    frame.quality.features=frame.features;
    frame.quality.ambientStrength=1.f;
    frame.quality.temporalFrames=16;
    for (int i=0;i<8;++i) render();
    auto before=read();
    const auto passes=renderer.Stats().reconstructionPasses;
    scene.camera.eye.x=.65f;
    render();
    auto moved=read();
    if (renderer.Stats().reconstructionPasses!=passes+1 || renderer.Stats().temporalFrameIndex!=8)
        throw std::runtime_error("mirror test did not exercise accumulated optics");
    ++scene.worldHistoryId;
    render();
    auto fresh=read();
    int changed=0;
    for (int i=0;i<320*240;++i)
        if (before[4*i]>180 && before[4*i+1]<80 && fresh[4*i]<120) ++changed;
    if (changed<100 || moved!=fresh) throw std::runtime_error("first strafe frame retained reflected colour");
    if (!stbi_write_png((root/"mirror-before.png").string().c_str(),320,240,4,before.data(),320*4) ||
        !stbi_write_png((root/"mirror-moved.png").string().c_str(),320,240,4,moved.data(),320*4))
        throw std::runtime_error("mirror capture failed");
    std::printf("[Ray history] mirror strafe fresh match, vacated red pixels=%d\n",changed);
}

// A flat receiver at z=-6, a ray-only blocker and one stochastic shadow
// sample give a binary raw mask. After two frames 2*history-old must also
// be binary, but only when old comes from the right reprojected texel.
template<class Render>
static void CheckMovingShadow(FRHIDevice& device, FSceneRenderer& renderer, FSceneRenderFrame& frame, Render render)
{
    const auto original=frame;
    auto& scene=frame.scene;
    scene.meshes={scene.meshes[0],scene.meshes[7]};
    scene.visibleMeshIndices={0}; scene.meshes[1].rasterVisible=false;
    scene.meshes[1].modelTransform[3]=glm::vec4(.1f,0,-4,1);
    scene.pointLights={{{0,0,-2},glm::vec3(20)}};
    frame.features.rayTracedGI=false;
    frame.features.shadows=frame.features.rayTracedShadows=true;
    frame.quality.features=frame.features;
    frame.quality.shadowSoftness=.11f; frame.quality.shadowSamples=1;
    render();
    const auto first=ReadRayTestTexture(device,renderer.TemporalRayForTesting(true));
    // Width 320, near .1 and half frustum .082 give .03075 world units/texel.
    scene.camera.eye+=glm::vec3(.246f,.1845f,0);
    render();
    const auto second=ReadRayTestTexture(device,renderer.TemporalRayForTesting(true));
    int mixed=0, valid=0, wrong=0, compared=0;
    for (int y=70;y<170;++y) for (int x=100;x<220;++x) {
        int i=y*320+x;
        float v=second[i].r;
        if (std::abs(v-.5f)<.01f) ++mixed;
        const auto fits=[&](float previous) {
            const float raw=2.f*v-previous;
            return std::abs(raw)<.01f || std::abs(raw-1.f)<.01f;
        };
        valid+=fits(first[i-6*320+8].r);
        wrong+=fits(first[i].r);
        ++compared;
    }
    std::printf("[Ray history] shadow motion mixed=%d aligned=%d same-pixel=%d total=%d\n",
                mixed,valid,wrong,compared);
    if (mixed<100 || valid<compared-10 || valid<wrong+100)
        throw std::runtime_error("shadow history did not follow receiver in X and Y");
    frame=original;
}

// A single, matching history texel makes every hit sensitive to the tested
// condition. Removing either clip rejection admits the bright control.
template<class Render>
static void CheckHitHistory(FRHIDevice& device, FSceneRenderer& renderer, FSceneRenderFrame& frame, Render render)
{
    frame.scene.meshes.resize(2);
    frame.scene.visibleMeshIndices={0,1};
    frame.scene.pointLights.clear();
    for (auto& m : frame.scene.meshes) {
        m.modelTransform[0][0]=m.modelTransform[1][1]=10000.f;
        m.normalTransform=glm::transpose(glm::inverse(glm::mat3(m.modelTransform)));
    }
    frame.scene.environment.horizon=frame.scene.environment.zenith=glm::vec3(.6f);
    frame.quality.ambientStrength=1.f;
    frame.quality.temporalFrames=1; // isolate hit reuse from temporal filtering
    auto make=[&](ERHIPixelFormat format, const void* data) {
        FRHITextureDesc desc;
        desc.width=desc.height=1; desc.format=format; desc.initialData=data;
        auto tex=device.CreateTexture(desc);
        if (!tex) throw std::runtime_error("missing injected GI texture");
        return tex;
    };
    const auto f=ERHIPixelFormat::RGBA32F;
    glm::vec4 z(.5f), n(0,0,-1,0), bright(8,8,8,1);
    glm::uvec2 id(2,2);
    auto depth=make(f,&z), normal=make(f,&n), identity=make(ERHIPixelFormat::RG32UI,&id);
    auto gi=make(f,&bright);
    FRayHistoryView view{glm::mat4(0), depth.get(), normal.get(), identity.get(), gi.get()};
    const bool vk=dynamic_cast<FVulkanDevice*>(&device)!=nullptr;
    const auto sample=[&](FRayHistoryView history, bool reset=true) {
        if (reset) ++frame.scene.worldHistoryId;
        FSceneRenderer::hitHistoryForTesting=&history;
        render();
        FSceneRenderer::hitHistoryForTesting=nullptr;
        return ReadRayTestTexture(device,renderer.FilteredGIForTesting());
    };
    const auto mean=[](const auto& values) {
        double sum=0;
        for (auto v:values) sum+=v.r;
        return sum/values.size();
    };
    // The second wall lies behind the eye. Keep z/w and the mirrored
    // projection valid so no other test can rescue a missing w rejection.
    view.viewProj[2][3]=-1.f;
    view.viewProj[2][2]=vk ? -.5f : 0.f;
    const auto ibl=sample({});
    const auto expectFallback=[&](const char* reason) {
        if (sample(view)!=ibl) throw std::runtime_error(std::string("unexpected GI reuse: ")+reason);
    };
    expectFallback("behind eye");
    view.viewProj[2]*=-1.f; // in front, all tests pass
    const double control=mean(sample(view));
    if (!(mean(ibl)>.01 && control>mean(ibl)*3.0))
        throw std::runtime_error("GI rejection negative control did not reuse the matched texel");
    view.viewProj[2][0]=1.5f;
    expectFallback("off-screen right");
    view.viewProj[2][0]=0;
    view.viewProj[2][2]=2;
    expectFallback("beyond far plane");
    view.viewProj[2][2]=vk ? .5f : 0.f;
    view.normal=nullptr;
    expectFallback("missing normal texture");
    view.normal=normal.get();
    // Every pixel would import this single poisoned texel without the
    // hit guard. Require exact IBL at every receiver and next-frame recovery.
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        auto poison=bright;
        poison.g=invalid;
        auto bad=make(f,&poison);
        view.filteredGI=bad.get();
        expectFallback("non-finite hit");
        view.filteredGI=gi.get();
        if (std::abs(mean(sample(view,false))-control)>.001) throw std::runtime_error("GI did not recover in one frame");
    }
    std::printf("[Ray history] behind/off-screen IBL=%.6f matched control=%.6f NaN/Inf recovered\n",
                mean(ibl),control);
}

template<class Render, class Read>
static void CheckCornell(FRHIDevice& device, FSceneRenderer& renderer, FSceneRenderFrame& frame,
                         const std::filesystem::path& root, Render render, Read read)
{
    const auto mean = [&] {
        const auto pixels = ReadRayTestTexture(device, renderer.FilteredGIForTesting());
        double sum=0;
        for (auto p : pixels) sum+=.2126*p.r+.7152*p.g+.0722*p.b;
        return sum/pixels.size();
    };
    const auto capture = [&](const char* name) {
        auto pixels=read();
        if (!stbi_write_png((root/name).string().c_str(),320,240,4,pixels.data(),320*4))
            throw std::runtime_error("Cornell PNG failed");
    };
    const auto restart = [&] {
        ++frame.scene.worldHistoryId;
        render();
        if (renderer.Stats().temporalFrameIndex!=0) throw std::runtime_error("world switch retained GI");
    };
    // Matched camera, RNG sequence and 32-frame averaging. Only feedback differs.
    const FRayHistoryView empty{};
    FSceneRenderer::hitHistoryForTesting=&empty;
    restart();
    const auto fresh=read();
    for (int i=1;i<32;++i) render();
    const double single=mean();
    capture("single.png");
    FSceneRenderer::hitHistoryForTesting=nullptr;
    restart();
    if (read()!=fresh) throw std::runtime_error("first frame after world switch differs");
    std::vector<glm::vec4> last;
    double initialMean=0, earlyMean=0, lateMean=0, multi=0, maxChange=0, earlyVariance=0, lateVariance=0;
    for (int i=0;i<32;++i) {
        if (i) render();
        if (i<=3 || i==8 || i>=27) {
            const double next=mean();
            if (!i) initialMean=next;
            if (i==8) earlyMean=next;
            if (i==27) lateMean=next;
            if (i>=28) maxChange=(std::max)(maxChange,std::abs(next-multi));
            multi=next;
            const auto now=ReadRayTestTexture(device,renderer.TemporalRayForTesting(false));
            if ((i>0 && i<=3) || i>=28) {
                double diff=0;
                for (size_t j=0;j<now.size();++j) {
                    auto d=glm::vec3(now[j]-last[j]);
                    diff+=glm::dot(d,d);
                }
                (i<=3 ? earlyVariance : lateVariance)+=diff/now.size();
            }
            last=now;
        }
    }
    capture("multi.png");
    const double earlySlope=(earlyMean-initialMean)/8, lateSlope=(multi-lateMean)/4;
    std::printf("[Cornell] single=%.7f multi=%.7f last4_max_relative_delta=%.7f slopes=%.7f/%.7f pixel_deltas=%.7f/%.7f\n",
                single,multi,maxChange/multi,earlySlope,lateSlope,earlyVariance/3,lateVariance/4);
    if (!(single>0 && multi>1.05*single && maxChange<.015*multi &&
          std::abs(lateSlope)<.5*earlySlope && lateVariance/4<.15*earlyVariance/3))
        throw std::runtime_error("Cornell GI did not brighten, converge and reduce per-pixel noise");
    frame.scene.camera.eye+=glm::vec3(.246f,.1845f,0);
    render();
    const auto moved=ReadRayTestTexture(device,renderer.TemporalRayForTesting(false));
    double aligned=0, unaligned=0;
    // Exposed back wall. In top-down readback the previous sample is
    // eight columns right and six rows up on both backends.
    for (int y=69;y<92;++y) for (int x=88;x<220;++x) {
        int i=y*320+x;
        aligned+=glm::length(glm::vec3(moved[i]-last[i-6*320+8]));
        unaligned+=glm::length(glm::vec3(moved[i]-last[i]));
    }
    std::printf("[Cornell] GI motion aligned=%.5f same-pixel=%.5f\n",aligned,unaligned);
    if (!(aligned<.65*unaligned && renderer.Stats().temporalFrameIndex==32))
        throw std::runtime_error("moving GI failed the shifted-history control");
    for (int i=1;i<6;++i) {
        frame.scene.camera.eye.x+=.07f;
        render();
        if (renderer.Stats().temporalFrameIndex!=unsigned(32+i))
            throw std::runtime_error("camera motion reset the sequence");
    }
    capture("motion.png");
    frame.scene.camera.eye.z-=3.f;
    render();
    if (renderer.Stats().temporalFrameIndex!=0) throw std::runtime_error("camera cut retained history");
    frame.scene.camera.eye=glm::vec3(0);
    render(); render();
    auto* fullTarget=frame.target;
    FRHITextureDesc desc;
    desc.width=160; desc.height=120; desc.renderTarget=true;
    auto image=device.CreateTexture(desc);
    if (!image) throw std::runtime_error("resize target allocation failed");
    auto resizedTarget=FRenderTarget::ExternalTexture(*image,device.ContextGeneration());
    frame.target=&resizedTarget; frame.targetWidth=160; frame.targetHeight=120;
    render();
    if (renderer.Stats().temporalFrameIndex!=0) throw std::runtime_error("resize retained history");
    frame.target=fullTarget; frame.targetWidth=320; frame.targetHeight=240;
    render();
    if (renderer.Stats().temporalFrameIndex!=0 || read()!=fresh)
        throw std::runtime_error("resize back differed from fresh GI");

    CheckMovingShadow(device,renderer,frame,render);
    CheckHitHistory(device,renderer,frame,render);
    if (auto* vk=dynamic_cast<FVulkanDevice*>(&device)) {
        CheckRayRejection(*vk);
        CheckMovingMirror(renderer,frame,root,render,read);
    }
    std::puts("[Cornell] PASS convergence, camera, cut, resize, world, off-screen IBL");
}

static int RunRaySceneCapture(int argc, char** argv) {
    std::string config, output, deviceName, effect;
    bool tessProbe=false, tessPoint=false;
    bool bvhProbe=false, defaultMagnitude=false, moving=false, mirrorProbe=false;
    int stress=0;
    bool threaded=true, hdr=false, hardShadow=false, diffuseOnly=false, normalMap=false, ormMap=false, lightRight=false, gouraud=false, flat=false, greenUpPlane=false, greenUpRay=false;
    int frames=1;
    for(int i=2;i<argc;++i) {
        const std::string arg(argv[i]);
        if(arg.rfind("--config=",0)==0) config=arg.substr(9);
        else if(arg.rfind("--output-dir=",0)==0) output=arg.substr(13);
        else if(arg.rfind("--device=",0)==0) deviceName=arg.substr(9);
        else if(arg.rfind("--effect=",0)==0) effect=arg.substr(9);
        else if(arg=="--shadow-softness=0") hardShadow=true;
        else if(arg=="--diffuse-only") diffuseOnly=true;
        else if(arg=="--green-up-plane") greenUpPlane=true;
        else if(arg=="--bvh-shadow") bvhProbe=true;
        else if(arg=="--bvh-default") defaultMagnitude=true;
        else if(arg=="--bvh-moving") moving=true;
        else if(arg=="--bvh-mirror") mirrorProbe=true;
        else if(arg=="--bvh-cap") stress=1;
        else if(arg=="--bvh-stress") stress=2;
        else if(arg=="--ray-brute") UVulkanRayTracingBackend::bruteForceForTest=true;
        else if(arg=="--ray-no-bake") UVulkanRayTracingBackend::skipBakeForTest=true;
        else if(arg=="--tess-sun") tessProbe=true;
        else if(arg=="--tess-point") tessProbe=tessPoint=true;
        else if(arg=="--green-up-ray") greenUpRay=true;
        else if(arg=="--normal-map") normalMap=true;
        else if(arg=="--orm-map") ormMap=true;
        else if(arg=="--flat") flat=true;
        else if(arg=="--light-right") lightRight=true;
        else if(arg=="--gouraud") gouraud=true;
        else if(arg=="--thread=0") threaded=false;
        else if(arg=="--thread=1") threaded=true;
        else if(arg=="--hdr=0") hdr=false;
        else if(arg=="--hdr=1") hdr=true;
        else if(arg.rfind("--frames=",0)==0) {
            const auto value=arg.substr(9); char* end=nullptr;
            const long parsed=std::strtol(value.c_str(),&end,10);
            if(value.empty() || *end || parsed<1 || parsed>1000) { std::fprintf(stderr,"invalid frame count\n"); return 2; }
            frames=static_cast<int>(parsed);
        } else { std::fprintf(stderr,"unknown ray capture argument: %s\n",arg.c_str()); return 2; }
    }
    const bool glassProbe = config == "glass-clear" || config == "glass-005" ||
                            config == "glass-030" || config == "glass-060";
    const bool materialProbe = glassProbe || config == "specular" || config == "thin";
    const bool alpha = config == "alpha-phong-off" || config == "alpha-phong-on" ||
                       config == "alpha-pbr-off" || config == "alpha-pbr-on";
    const bool cornell = config == "cornell";
    const bool sun = config == "sun-phong" || config == "sun-pbr";
    if (tessProbe && !sun) return 2;
    if ((bvhProbe || moving || mirrorProbe || stress) && !tessProbe) return 2;
    const float sceneScale = defaultMagnitude ? 4.f/.38f : 1.f;
    const bool grid = config == "pbr-off" || config == "pbr-on";
    if((!cornell && !materialProbe && !grid && !sun && !alpha && config!="deterministic" && config!="stochastic") || output.empty()) {
        std::fprintf(stderr,"ray capture requires --config=deterministic|stochastic|cornell|pbr-off|pbr-on|sun-phong|sun-pbr|specular|thin|glass-{clear,005,030,060}|alpha-{phong,pbr}-{on,off} and --output-dir\n"); return 2;
    }
    if(!effect.empty() && effect!="shadow" && effect!="gi" && effect!="reflection") return 2;
    const bool requestedVulkan = RequestedVulkan();
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread",1,"Render thread mode")->Set(threaded ? "1":"0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device","","Vulkan device")->Set(deviceName.c_str());
    FVulkanSmokeApp app;
    if(!app.Init(320,240,"Ray scene capture")) {
        if(requestedVulkan && VulkanDeviceUnavailable(app)) { std::printf("SKIP: Vulkan backend unavailable\n"); return 0; }
        return 1;
    }
    if(requestedVulkan && app.RHIBackend()!=ERHIBackend::Vulkan) {
        if(VulkanDeviceUnavailable(app)) {std::printf("SKIP: Vulkan backend unavailable\n"); return 0;}
        std::fprintf(stderr,"ray capture fell back to OpenGL\n"); return 1;
    }
    FEngineLoop loop; bool started=false;
    try {
        if(loop.Init(app)!=0) throw std::runtime_error("engine initialization failed"); started=true;
        if (const int status=CheckRequestedVulkan(app, requestedVulkan, &loop); status>=0) return status;
        std::filesystem::create_directories(std::filesystem::u8path(output));
        auto cube=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.8f)));
        auto sphere=std::unique_ptr<UMesh>(UMesh::GenerateSphere(.65f,grid || materialProbe ? 96 : 32,grid || materialProbe ? 48 : 16));
        auto plane=std::unique_ptr<UMesh>(UMesh::GeneratePlane(glm::vec2(greenUpPlane ? 1.f : 8.f)));
        FRenderScene scene; scene.camera.nearDistance=.1f;
        scene.camera.left=-.1f; scene.camera.rightPlane=.1f; scene.camera.bottom=-.075f; scene.camera.top=.075f;
        auto add=[&](UMesh* mesh,glm::vec3 position,FResolvedRenderMaterial material,unsigned identity) {
            if (diffuseOnly) material.microOcclusion = 0.0f;
            FRenderMeshInstance instance; instance.mesh=mesh; instance.shadingModel=scene.shadingModel;
            instance.modelTransform=glm::translate(glm::mat4(1),position);
            instance.normalTransform=glm::mat3(1); instance.materialOverride=material;
            instance.materialOverrideIdentity=identity; instance.objectIdentity=identity;
            scene.visibleMeshIndices.push_back(scene.meshes.size()); scene.meshes.push_back(std::move(instance));
        };
        Material normalFixture;
        if (normalMap) {
            auto& map = normalFixture.normalPixels;
            map.width = map.height = 128; map.channels = 3;
            map.data.resize(128 * 128 * 3);
            for (int y = 0; y < 128; ++y) for (int x = 0; x < 128; ++x) {
                const float u = (x + .5f) * 6.2831853f * 4.f / 128.f;
                const float v = (y + .5f) * 6.2831853f * 4.f / 128.f;
                const float fade = std::sin(3.14159265f * (y + .5f) / 128.f);
                const glm::vec3 n = glm::normalize(glm::vec3(-.5f * fade * fade * std::cos(u) * std::sin(v), .5f * fade * fade * std::sin(u) * std::cos(v), 1.f));
                for (int c = 0; c < 3; ++c) map.data[(y * 128 + x) * 3 + c] = static_cast<unsigned char>(std::lround((n[c] * .5f + .5f) * 255.f));
            }
        }
        if (ormMap) {
            auto& map = normalFixture.ormPixels;
            map.width = map.height = 1; map.channels = 3; map.data = {64,128,192};
        }
        if (greenUpPlane) {
            auto& map = normalFixture.normalPixels;
            map.width = map.height = 1; map.channels = 3; map.data = {128,192,255};
        }
        if (normalMap || ormMap || greenUpPlane) normalFixture.MarkRuntimeDirty();
        if (cornell) {
            scene.shadingModel = app.VulkanDevice() ? ERenderShadingModel::Pbr : ERenderShadingModel::Phong;
            scene.environment.horizon = scene.environment.zenith = glm::vec3(0);
            scene.pointLights = {{{0,1.65f,-3}, glm::vec3(5)}};
            scene.camera.left = -.082f; scene.camera.rightPlane = .082f;
            scene.camera.bottom = -.0615f; scene.camera.top = .0615f;
            auto box = [&](glm::vec3 center, glm::vec3 extent, glm::vec3 color, float emission=0.f) {
                FResolvedRenderMaterial m;
                m.baseColor = color; m.roughness = .9f; m.emissive = glm::vec3(emission);
                add(cube.get(), center, m, unsigned(scene.meshes.size()+1));
                auto& inst = scene.meshes.back();
                inst.modelTransform = glm::scale(inst.modelTransform, extent/.8f);
                inst.normalTransform = glm::transpose(glm::inverse(glm::mat3(inst.modelTransform)));
            };
            const glm::vec3 plaster(.72f);
            box({0,0,-6.1f}, {2.6f,2.1f,.1f}, plaster);
            box({0,0,.6f}, {2.6f,2.1f,.1f}, plaster);
            box({-2.6f,0,-2.75f}, {.1f,2.1f,3.25f}, {.8f,.08f,.04f});
            box({2.6f,0,-2.75f}, {.1f,2.1f,3.25f}, {.055f,.63f,.13f});
            box({0,-2.1f,-2.75f}, {2.5f,.1f,3.25f}, plaster);
            box({0,2.1f,-2.75f}, {2.5f,.1f,3.25f}, plaster);
            box({0,1.97f,-4.25f}, {.82f,.025f,.58f}, plaster, 3.f);
            box({-.9f,-1.25f,-3.7f}, {.62f,.75f,.62f}, plaster);
            box({.92f,-.78f,-4.72f}, {.57f,1.22f,.65f}, plaster);
        } else if (materialProbe) {
            scene.shadingModel = ERenderShadingModel::Pbr;
            const bool row = config == "specular";
            const float halfWidth = row ? .050f : .021f;
            scene.camera.left = -halfWidth; scene.camera.rightPlane = halfWidth;
            scene.camera.bottom = -.75f * halfWidth; scene.camera.top = .75f * halfWidth;
            scene.environment.horizon = glm::vec3(.025f,.045f,.085f);
            scene.environment.zenith = glm::vec3(.22f,.36f,.55f);
            if (row) {
                scene.directionalLights = {{{0,0,-1}, glm::vec3(.4f), false}};
                for (int i = 0; i < 3; ++i) {
                    FResolvedRenderMaterial m;
                    m.baseColor = {.04f,.14f,.28f};
                    m.roughness = .14f; m.specular = .5f*i;
                    add(sphere.get(), {1.55f*(i-1),0,-5}, m, i+1);
                }
            } else {
                FResolvedRenderMaterial m;
                m.blendMode = EMaterialBlendMode::Translucent;
                m.rayTracedGlass = glassProbe;
                m.baseColor = {.08f,.55f,.75f}; m.transmittanceColor = {.85f,.96f,1.f};
                m.opacity = glassProbe ? 0.f : .18f;
                if (config == "glass-clear") {
                    Material legacy;
                    FLoadArchive load("blendMode = Translucent\nrayTracedGlass = 1\nroughness = 0.5\nopacity = 0\n");
                    legacy.Serialize(load);
                    m.rayTracedGlass = legacy.rayTracedGlass;
                    m.roughness = legacy.roughness;
                } else m.roughness = config == "glass-005" ? .05f :
                              config == "glass-030" ? .3f : config == "glass-060" ? .6f : .12f;
                if (glassProbe && !IsClosedTriangleMesh(*sphere)) throw std::runtime_error("open glass probe");
                add(sphere.get(), {0,0,-5}, m, 1);
                for (int i = -5; i <= 5; ++i) {
                    FResolvedRenderMaterial stripe;
                    stripe.baseColor = glm::vec3(0);
                    stripe.microOcclusion = 0;
                    stripe.emissive = i%2 ? glm::vec3(.65f,.19f,.035f) : glm::vec3(.012f,.045f,.09f);
                    add(cube.get(), {.31f*i,0,-7}, stripe, i+7);
                    auto& item = scene.meshes.back();
                    item.modelTransform = glm::scale(item.modelTransform, glm::vec3(.19f,2.f,.1f));
                    item.normalTransform = glm::transpose(glm::inverse(glm::mat3(item.modelTransform)));
                }
                // Clear is an unlit smooth-path control, independent of the new direct highlights.
                if (config != "glass-clear") {
                    scene.directionalLights = {{glm::normalize(glm::vec3(-1,-.3f,.55f)), glm::vec3(2.5f), false}};
                    scene.pointLights = {{{-1.6f,1.2f,-5.8f}, glm::vec3(12.f)}};
                }
            }
            for (const auto& item : scene.meshes) scene.materialsByIdentity.push_back(*item.materialOverride);
        } else if (alpha) {
            scene.shadingModel = config.find("pbr") != std::string::npos ? ERenderShadingModel::Pbr : ERenderShadingModel::Phong;
            scene.camera.eye = {0,6,0}; scene.camera.backward = {0,1,0}; scene.camera.up = {0,0,-1};
            scene.camera.left = -.08f; scene.camera.rightPlane = .08f;
            scene.camera.bottom = -.06f; scene.camera.top = .06f;
            plane.reset(UMesh::GeneratePlane({5.f,3.2f}));
            for (int i = 0; i < 3; ++i) {
                FResolvedRenderMaterial sheet;
                sheet.blendMode = EMaterialBlendMode::Translucent;
                sheet.twoSided = true;
                sheet.opacity = .3f + .15f*i;
                sheet.bTessellation = i == 1;
                sheet.emissive[i] = .4f;
                sheet.baseColor = sheet.emissive + glm::vec3(.08f);
                add(plane.get(), {(.8f-i)*.8f, .75f*(i-1), .65f*(i-1)}, sheet, i+1);
            }
            FResolvedRenderMaterial solid;
            solid.baseColor = {.85f,.63f,.28f}; solid.emissive = {.08f,.04f,.01f};
            add(cube.get(), {-1.25f,1.95f,0}, solid, 4);
            solid.baseColor = {.17f,.55f,.75f}; solid.emissive = {.02f,.04f,.09f};
            add(sphere.get(), {1.25f,-1.95f,0}, solid, 5);
            for (auto& item : scene.meshes) {
                item.hasBounds = true;
                item.boundsMax = item.mesh == plane.get() ? glm::vec3(2.5f,0.f,1.6f) : glm::vec3(.8f);
                item.boundsMin = -item.boundsMax;
            }
            scene.pointLights = {{{-2,5,-1}, glm::vec3(18.f)}};
            scene.directionalLights = {{glm::normalize(glm::vec3(.9f,-1.f,-.45f)), glm::vec3(.8f), true}};
        } else if (greenUpPlane) {
            scene.shadingModel = gouraud ? ERenderShadingModel::Gouraud : ERenderShadingModel::Pbr;
            scene.camera.eye = {0,1.7f,0}; scene.camera.right = {1,0,0};
            scene.camera.up = {0,0,-1}; scene.camera.backward = {0,1,0};
            scene.camera.left=-.07f; scene.camera.rightPlane=.07f;
            scene.camera.bottom=-.0525f; scene.camera.top=.0525f;
            scene.environment.horizon = scene.environment.zenith = glm::vec3(0);
            FResolvedRenderMaterial material; material.baseColor=glm::vec3(.7f); material.roughness=.8f;
            material.source=&normalFixture; material.runtimeRevision=normalFixture.RuntimeRevision();
            add(plane.get(), glm::vec3(0), material, 1);
            scene.pointLights = {{glm::vec3(0,1,-1),glm::vec3(3.f)}};
        } else if (sun) {
            scene.shadingModel = config == "sun-pbr" ? ERenderShadingModel::Pbr : ERenderShadingModel::Phong;
            scene.camera.eye = {0,4.2f,6.f};
            scene.camera.backward = glm::normalize(glm::vec3(0,3.6f,6.f));
            scene.camera.up = glm::cross(scene.camera.backward, scene.camera.right);
            scene.camera.left=-.06f; scene.camera.rightPlane=.06f;
            scene.camera.bottom=-.045f; scene.camera.top=.045f;
            auto place = [&](UMesh* mesh, glm::vec3 position, glm::vec3 color, float roughness) {
                FResolvedRenderMaterial material;
                material.baseColor = color; material.roughness = roughness;
                add(mesh, position, material, unsigned(scene.meshes.size()+1));
                auto& instance = scene.meshes.back();
                instance.hasBounds = true;
                instance.boundsMin = instance.boundsMax = mesh->vertices.front().position;
                for (const auto& vertex : mesh->vertices) {
                    instance.boundsMin = glm::min(instance.boundsMin, vertex.position);
                    instance.boundsMax = glm::max(instance.boundsMax, vertex.position);
                }
            };
            place(plane.get(), {0,0,0}, {.46f,.48f,.52f}, .85f);
            place(cube.get(), {-1.8f,.8f,-1.6f}, {.7f,.19f,.08f}, .65f);
            place(cube.get(), {1.15f,.8f,-1.6f}, {.17f,.32f,.7f}, .5f);
            place(sphere.get(), {-1.6f,.65f,1.25f}, {.12f,.5f,.32f}, .35f);
            place(sphere.get(), {.75f,.65f,1.2f}, {.88f,.54f,.13f}, .25f);
            scene.directionalLights.push_back({glm::normalize(glm::vec3(.9f,-1.f,-.45f)), {1.35f,1.25f,1.1f}, true});
        } else if (grid) {
            scene.shadingModel = flat ? ERenderShadingModel::Flat : gouraud ? ERenderShadingModel::Gouraud : ERenderShadingModel::Pbr;
            scene.camera.left = -.052f; scene.camera.rightPlane = .052f;
            scene.camera.bottom = -.039f; scene.camera.top = .039f;
            scene.environment.horizon = glm::vec3(.25f, .28f, .34f);
            scene.environment.zenith = glm::vec3(.65f, .75f, .9f);
            constexpr float roughness[] = { .1f, .5f, .9f };
            for (int row = 0; row < 2; ++row) {
                for (int col = 0; col < 3; ++col) {
                    FResolvedRenderMaterial material;
                    material.baseColor = glm::vec3(.86f, .34f, .095f);
                    material.metallic = float(row);
                    material.roughness = roughness[col];
                    if (normalMap || ormMap) { material.source = &normalFixture; material.runtimeRevision = normalFixture.RuntimeRevision(); }
                    add(sphere.get(), glm::vec3((col - 1) * 1.55f, row ? -.77f : .77f, -5.f),
                        material, 1 + row * 3 + col);
                }
            }
            scene.pointLights = {{glm::vec3(lightRight ? 3.f : -1.f, 3.f, 1.f), glm::vec3(35.f)}};
        } else {
            FResolvedRenderMaterial mirror; mirror.baseColor=glm::vec3(.9f,.56f,.32f); mirror.metallic=1.0f; mirror.roughness=.12f;
            FResolvedRenderMaterial glass; glass.baseColor=glm::vec3(.7f,.85f,1.f); glass.blendMode=EMaterialBlendMode::Translucent; glass.rayTracedGlass=true; glass.opacity=.2f; glass.refraction=1.52f;
            FResolvedRenderMaterial floor; floor.baseColor=glm::vec3(.3f,.5f,.3f);
            add(cube.get(),glm::vec3(-.8f,0.f,-5.f),mirror,1);
            add(sphere.get(),glm::vec3(.8f,0.f,-5.f),glass,2);
            add(plane.get(),glm::vec3(0.f,-.9f,-5.f),floor,3);
            scene.pointLights={{glm::vec3(-2.f,3.f,-3.f),glm::vec3(30.f)}, {glm::vec3(2.f,2.f,-4.f),glm::vec3(15.f,8.f,5.f)}};
        }
        if (tessProbe) {
            scene.meshes.clear();
            scene.visibleMeshIndices.clear();
            scene.camera.eye = {0,2.7f,5};
            scene.camera.backward = glm::normalize(glm::vec3(0,2.3f,5));
            scene.camera.up = glm::cross(scene.camera.backward, scene.camera.right);
            scene.camera.left=-.052f; scene.camera.rightPlane=.052f;
            scene.camera.bottom=-.039f; scene.camera.top=.039f;
            plane = TessellationPlane();
            sphere.reset(UMesh::GenerateSphere(.78f, 16, 10));
            plane->material.baseColor = {.42f,.57f,.68f};
            sphere->material.baseColor = {.95f,.35f,.095f};
            sphere->material.roughness = .35f;
            add(plane.get(), {0,0,0}, CheckerHeight(plane->material, .19f), 1);
            add(sphere.get(), {-.48f,1,0}, CheckerHeight(sphere->material, .38f), 2);
            for (auto& item : scene.meshes) {
                item.hasBounds = true;
                item.boundsMax = item.objectIdentity == 1 ? glm::vec3(2.5f,.1f,3.f) : glm::vec3(1.f);
                item.boundsMin = -item.boundsMax;
            }
            if (tessPoint) {
                scene.directionalLights.clear();
                scene.pointLights = {{{-3,4,2}, glm::vec3(34.f)}};
            }
        }
        if (stress) {
            scene.meshes.clear();
            scene.visibleMeshIndices.clear();
            // 8 longitude sectors, 4 rings = 64 patches. The longest
            // pole-to-ring UV edge reaches the level-64 limit.
            sphere.reset(UMesh::GenerateSphere(.85f,9,6));
            auto m = CheckerHeight(sphere->material,.1f);
            for (int i=0; i<stress; ++i) {
                m.displacementMagnitude += .01f;
                add(sphere.get(),{i ? 1.1f : -1.1f,1,0},m,i+1);
            }
        }
        if (mirrorProbe) {
            auto& mirror = *scene.meshes[0].materialOverride;
            mirror.metallic = 1.f;
            mirror.roughness = .045f;
            mirror.baseColor = glm::vec3(.92f);
            scene.meshes[1].materialOverride->emissive = {.3f,.065f,.008f};
        }
        if (defaultMagnitude) {
            // Scale the stage with the relief so the caster stays in frame.
            scene.camera.eye *= sceneScale;
            for (auto& item : scene.meshes) {
                item.modelTransform = glm::scale(glm::mat4(1),glm::vec3(sceneScale))*item.modelTransform;
                item.normalTransform = glm::mat3(1.f/sceneScale);
                item.materialOverride->displacementMagnitude = 4.f;
            }
            for (auto& light : scene.pointLights) {
                light.worldPosition = glm::vec3(-1.25f,2.5f,.75f)*sceneScale;
                light.sourceIntensity *= sceneScale*sceneScale;
            }
        }
        if (hdr && grid) {
            const auto path = std::filesystem::u8path(output) / "fixture.hdr";
            if (!WriteGridHDRI(path)) throw std::runtime_error("could not write sphere grid HDRI");
            scene.environment.skyPath = path.string();
        } else if (hdr) {
            const auto path=std::filesystem::u8path(output)/"fixture.hdr"; std::ofstream file(path,std::ios::binary);
            file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
            const unsigned char data[16]={120,80,60,129,30,100,180,129,50,120,40,129,200,150,40,129};
            file.write(reinterpret_cast<const char*>(data),sizeof(data)); file.close(); scene.environment.skyPath=path.string();
        }
        FRenderQuality quality; quality.features.rayTracing=true;
        if (grid) {
            quality.shadingModel = flat ? 0 : gouraud ? 1 : 3;
            quality.features.rayTracing = config == "pbr-on";
            quality.features.rayTracedTranslucency = false;
            quality.shadowMapResolution = 512;
            quality.shadowSoftness = 0.f;
        }
        if (sun) {
            quality.shadingModel = config == "sun-pbr" ? 3 : 2;
            quality.features.rayTracing = false;
            quality.features.shadows = quality.features.rayTracedShadows = true;
            quality.features.rayTracedReflections = quality.features.rayTracedTranslucency = false;
            quality.ambientStrength = .45f;
            quality.shadowSoftness = 0.f;
        }
        if (alpha) {
            quality.shadingModel = static_cast<int>(scene.shadingModel);
            quality.features.rayTracing = config.find("-on") != std::string::npos;
            quality.features.rayTracedTranslucency = false;
            quality.shadowSoftness = 0.f;
            quality.shadowMapResolution = 512;
        }
        if (stress || moving) quality.features.rayTracing = true;
        if (greenUpPlane) { quality.ambientStrength=0.f; quality.features.shadows=false; }
        if(hardShadow) quality.shadowSoftness=0.0f;
        quality.features.rayTracedGI=config=="stochastic"; quality.giSamples=quality.features.rayTracedGI ? 4 : 0;
        if(!effect.empty()) {
            quality.features.rayTracedShadows=effect=="shadow";
            quality.features.rayTracedGI=effect=="gi";
            quality.features.rayTracedReflections=effect=="reflection";
            quality.features.rayTracedTranslucency=false;
            if(effect=="gi") quality.giSamples=4;
        }
        quality.shadowSamples=config=="stochastic" ? 4 : 1; quality.temporalFrames=config=="stochastic" ? frames : 1;
        if (cornell) {
            quality.shadingModel = static_cast<int>(scene.shadingModel);
            quality.features.shadows = quality.features.rayTracedShadows = false;
            quality.features.rayTracedReflections = quality.features.rayTracedTranslucency = false;
            quality.features.rayTracedGI = true;
            quality.giSamples = 4; quality.giBounces = 1; quality.temporalFrames = 16;
        }
        if (materialProbe) {
            quality.shadingModel = 3;
            quality.features.rayTracing = quality.features.rayTracedTranslucency = glassProbe;
            quality.features.rayTracedReflections = false;
            quality.features.shadows = quality.features.rayTracedShadows = glassProbe;
            quality.ambientStrength = config == "specular" ? 0.f : .5f;
            quality.shadowSoftness = 0.f;
            quality.temporalFrames = std::min(frames, 32);
        }
        const auto selection=app.RayTracingBackendSelection();
        bool success=false; std::string error; std::vector<std::uint8_t> pixels;
        SubmitRenderingCommand("RaySceneCapture",[&] {
            try {
                std::unique_ptr<FRHIDevice> glDevice; FRHIDevice* device=app.VulkanDevice();
                if(!device) {glDevice=CreateRHIDevice(ERHIBackend::OpenGL,app.ContextGeneration(),error); device=glDevice.get();}
                if(!device) return;
                FSceneRenderer renderer(*device); renderer.Init();
                FRHITextureDesc desc; desc.width=320; desc.height=240; desc.format=ERHIPixelFormat::RGBA8; desc.renderTarget=true;
                auto image=device->CreateTexture(desc); if(!image) {error="target allocation failed"; return;}
                auto target=FRenderTarget::ExternalTexture(*image,device->ContextGeneration());
                FSceneRenderFrame frame; frame.scene=scene; frame.target=&target; frame.targetWidth=320; frame.targetHeight=240;
                frame.features=quality.features; frame.quality=quality;
                frame.backendSelection=selection;
                if(frame.features.rayTracing && !frame.backendSelection.IsAvailable()) {error="ray backend unavailable"; return;}
                frame.result=std::make_shared<bool>(false);
                const auto render = [&] {
                    if(app.VulkanDevice() && !app.VulkanDevice()->BeginFrame()) throw std::runtime_error("Vulkan frame unavailable");
                    renderer.RenderFrame_RenderThread(nullptr,frame);
                    if(app.VulkanDevice()) {app.VulkanDevice()->PresentRendered(); app.VulkanDevice()->WaitIdle();}
                    if(!*frame.result) throw std::runtime_error("ray frame rendering failed");
                };
                const auto read = [&] {
                    auto result = std::make_shared<FRHIReadbackResult>();
                    device->ReadbackTexture(*image, [result](FRHIReadbackResult&& value) { *result = std::move(value); });
                    device->FlushReadbacks();
                    if (!result->ok) throw std::runtime_error(result->error.empty() ? "ray readback did not complete" : result->error);
                    return std::move(result->bytes);
                };
                auto report = [&](const FWorldRendererStats& r) {
                    std::printf("[Ray BVH] device=%s blas=%zu triangles=%llu baked=%llu nodes=%llu depth=%llu/%llu "
                        "bake_ms=%.3f build_ms=%.3f tlas_ms=%.3f upload_ms=%.3f upload_bytes=%llu resident_bytes=%llu "
                        "uploads=%llu bakes=%llu reuses=%llu tlas=%llu\n",deviceName.c_str(),r.liveRayBLAS,
                        r.rayResidentBLASTriangles,r.rayResidentBakedTriangles,r.rayResidentBLASNodes,
                        r.rayMaximumBLASDepth,r.rayTLASDepth,r.rayDisplacementBakeMicroseconds/1000.,
                        r.rayBLASBuildMicroseconds/1000.,r.rayTLASBuildMicroseconds/1000.,r.rayBLASUploadMicroseconds/1000.,
                        r.rayBLASUploadBytes,r.rayResidentBLASBytes,r.rayBLASUploads,r.rayDisplacementBakes,
                        r.rayBLASReuses,r.rayTLASBuilds);
                };
                std::uint64_t firstBytes=0;
                std::vector<double> frameTimes, renderTimes;
                for(int i=0;i<frames;++i) {
                    if (moving) frame.scene.meshes[1].modelTransform[3].x += .002f;
                    const auto start = std::chrono::steady_clock::now();
                    render();
                    if (moving) {
                        auto r = renderer.Stats();
                        if (!i) firstBytes = r.rayBLASUploadBytes;
                        if (!firstBytes || firstBytes != r.rayBLASUploadBytes || r.rayBLASUploads != 1 ||
                            r.rayDisplacementBakes != 2 || r.rayTLASBuilds != i+1)
                            throw std::runtime_error("moving instance rebuilt geometry or skipped TLAS");
                    }
                    if (i >= 5) {
                        frameTimes.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count());
                        renderTimes.push_back(renderer.Stats().renderThreadMs);
                    }
                }
                if (!frameTimes.empty()) {
                    std::sort(frameTimes.begin(),frameTimes.end());
                    std::sort(renderTimes.begin(),renderTimes.end());
                    std::printf("[Ray timing] median_ms=%.4f render_ms=%.4f samples=%zu\n",
                        frameTimes[frameTimes.size()/2], renderTimes[renderTimes.size()/2], frameTimes.size());
                }
                const auto stats=renderer.Stats();
                report(stats);
                if (stress && (stats.rayResidentBakedTriangles != stress*262144u ||
                    stats.rayResidentBLASBytes > 100u*1024*1024))
                    throw std::runtime_error("invalid stress budget");
                auto* map = device->GlobalShaderMap();
                if (!frame.features.rayTracing) {
                    if (stats.rayResourceAllocations || stats.rayBufferUploadCalls || stats.rayTextureUploadCalls ||
                        stats.rayDisplacementBakes || stats.rayBLASUploadBytes)
                        throw std::runtime_error("ray work while disabled");
                    if (stats.rayFactoryCalls || stats.rayDispatches || !map ||
                        map->IsComputeCompiled("RayEffects", 0) || map->IsComputeCompiled("RayEffects", 1))
                        throw std::runtime_error("RT-off grid loaded ray shaders");
                } else if(stats.rayDispatches<static_cast<unsigned>(frames) || (effect!="reflection" && stats.reconstructionPasses==0)) {
                    throw std::runtime_error("ray dispatch or reconstruction missing: " + stats.backendReason);
                }
                if(!effect.empty() && stats.liveRayOutputTextures!=1) {error="single effect must own exactly one ray output"; return;}
                std::printf("[Ray capture] owned-outputs=%zu\n",stats.liveRayOutputTextures);
                pixels = read();
                if (cornell) CheckCornell(*device,renderer,frame,std::filesystem::u8path(output),render,read);
                if (config == "glass-clear" && app.VulkanDevice()) CheckGlassOpacity(frame, render, read, pixels);
                if (alpha) {
                    if (!stats.shadowDrawCalls) throw std::runtime_error("missing translucent shadow maps");
                    if (app.VulkanDevice()) CheckTranslucency(frame, render, read);
                    else {
                        for (int i = 0; i < 3; ++i) frame.scene.meshes[i].rasterVisible = false;
                        frame.scene.visibleMeshIndices = {3,4};
                        render();
                        if (read() != pixels) throw std::runtime_error("GL failed to skip translucent geometry");
                    }
                }
                if (greenUpPlane) {
                    const auto topPixels = pixels;
                    frame.scene.pointLights[0].worldPosition.z = 1.f;
                    render();
                    const auto bottomPixels = read();
                    const std::size_t center = 4u * (120u * 320u + 160u);
                    const int top = topPixels[center], bottom = bottomPixels[center];
                    if (top <= bottom + 8) throw std::runtime_error("green-up plane is not brighter from image top: " + std::to_string(top) + " vs " + std::to_string(bottom));
                    const auto root=std::filesystem::u8path(output);
                    if (!stbi_write_png((root/"green-up-top.png").string().c_str(),320,240,4,topPixels.data(),320*4) ||
                        !stbi_write_png((root/"green-up-bottom.png").string().c_str(),320,240,4,bottomPixels.data(),320*4))
                        throw std::runtime_error("green-up plane PNG write failed");
                    std::printf("[Green-up plane] PASS top=%d bottom=%d\n",top,bottom);
                }
                auto checkCrease = [&](const auto& save) {
                    // Positive control for excessive bias. A high step at
                    // x=0 must shadow the low floor immediately to its right.
                    const auto& cam = frame.scene.camera;
                    auto& source = plane->material;
                    for (int y=0; y<128; ++y) for (int x=0; x<128; ++x)
                        source.displacementPixels.data[y*128+x] = x < 64 ? 255 : 0;
                    source.MarkRuntimeDirty();
                    auto& floor = *frame.scene.meshes[0].materialOverride;
                    floor.displacementMagnitude = .9f;
                    floor.runtimeRevision = source.RuntimeRevision();
                    frame.features.shadows = true;
                    if (bvhProbe) render(); // settle a level-1 edit preview
                    render();
                    const auto step = read();
                    save("crease.png", step);
                    frame.features.rayTracing = frame.features.shadows = false;
                    render();
                    const auto clear = read();
                    int strip = 0, occluded = 0;
                    for (int y=0; y<240; ++y) for (int x=0; x<320; ++x) {
                        const auto ray = cam.right*((x+.5f-160.f)*.104f/320.f)
                                       + cam.up*((119.5f-y)*.078f/240.f) - cam.backward*.1f;
                        if (ray.y >= 0) continue;
                        const auto world = cam.eye + ray*((-.45f-cam.eye.y)/ray.y);
                        if (world.x < .18f || world.x > .42f || std::abs(world.z) > 1.6f) continue;
                        ++strip;
                        const int p = (y*320+x)*4;
                        if (step[p]+40 < clear[p]) ++occluded;
                    }
                    std::printf("[Tessellation crease] samples=%d shadowed=%d\n",strip,occluded);
                    if (strip < 500 || occluded < 300 || occluded < strip/2)
                        throw std::runtime_error("relief shadow lost to bias");
                };
                if (bvhProbe || mirrorProbe) {
                    const auto root = std::filesystem::u8path(output);
                    auto save = [&](const char* file, const std::vector<uint8_t>& data) {
                        if (!stbi_write_png((root/file).string().c_str(),320,240,4,data.data(),320*4))
                            throw std::runtime_error("BVH capture write failed");
                    };
                    save("raster.png",pixels);
                    frame.features.rayTracing = true;
                    frame.features.rayTracedReflections = mirrorProbe;
                    render();
                    report(renderer.Stats());
                    auto ray = read();
                    save("ray.png",ray);
                    std::vector<uint8_t> pair;
                    for (int y=0; y<240; ++y)
                        for (auto* data : {&pixels, &ray})
                            pair.insert(pair.end(),data->begin()+y*1280,data->begin()+(y+1)*1280);
                    if (!stbi_write_png((root/"pair.png").string().c_str(),640,240,4,pair.data(),640*4))
                        throw std::runtime_error("BVH pair write failed");
                    if (bvhProbe) {
                        // Compare the sphere's orange pixels at the same camera samples.
                        frame.features.rayTracing = frame.features.shadows = false;
                        render();
                        const auto unshadowed = read();
                        int holes=0, matched=0;
                        for (size_t p=0; p<pixels.size(); p+=4) {
                            if (unshadowed[p]<=unshadowed[p+2]+20 || pixels[p]+40>=unshadowed[p]) continue;
                            ++holes;
                            if (ray[p]+40<unshadowed[p]) ++matched;
                        }
                        std::printf("[Ray relief] raster=%d matched=%d\n",holes,matched);
                        const bool control = UVulkanRayTracingBackend::skipBakeForTest;
                        if (!control && (holes<25 || matched*4<holes*3))
                            throw std::runtime_error("sphere relief shadow missing");

                        // Keep the camera and shadow map fixed at both sampling rates.
                        frame.quality.shadowMapResolution = 2048;
                        frame.scene.meshes[1].rasterVisible = false;
                        frame.scene.visibleMeshIndices.resize(1);
                        frame.scene.meshes[0].castShadow = false;
                        for (int ssaa : {1,2}) {
                            frame.quality.ssaa = ssaa;
                            frame.features.shadows = frame.features.rayTracing = true;
                            render();
                            const auto rt = read();
                            save(ssaa==1 ? "ray-shadow-1x.png" : "ray-shadow.png",rt);
                            frame.features.rayTracing = false;
                            render();
                            const auto raster = read();
                            save(ssaa==1 ? "raster-shadow-1x.png" : "raster-shadow.png",raster);
                            frame.features.shadows = false;
                            render();
                            const auto lit = read();
                            save(ssaa==1 ? "clear-1x.png" : "clear.png",lit);
                            auto dark = [&](const auto& data,int p) { return data[p*4]+12 < lit[p*4]; };
                            auto distant = [&](const auto& data,int x,int y) {
                                for (int j=std::max(y-2,0); j<=std::min(y+2,239); ++j)
                                    for (int i=std::max(x-2,0); i<=std::min(x+2,319); ++i)
                                        if (dark(data,320*j+i)) return false;
                                return true;
                            };
                            int a=0,b=0,both=0,farA=0,farB=0;
                            for (int y=0; y<240; ++y) for (int x=0; x<320; ++x) {
                                const int p=320*y+x;
                                const bool u=dark(raster,p), v=dark(rt,p);
                                a+=u; b+=v; both+=u && v;
                                farA+=u && distant(rt,x,y);
                                farB+=v && distant(raster,x,y);
                            }
                            const double iou=double(both)/std::max(1,a+b-both);
                            std::printf("[Ray shadow] ssaa=%d raster=%d ray=%d IoU=%.6f far=%d/%d\n",
                                        ssaa,a,b,iou,farA,farB);
                            const bool pass = ssaa==1 ? iou>=.90 : iou>=.95 && farA*200<=a && farB*200<=b;
                            if (control ? ssaa==2 && iou>=.95 : !pass)
                                throw std::runtime_error("BVH shadow silhouette check failed");
                        }
                        frame.scene.meshes.resize(1);
                        // Use the T1 receiver framing at either magnitude. The caster
                        // and receiver had different original height ranges.
                        const float receiverScale = defaultMagnitude ? 4.f/.19f : 1.f;
                        if (defaultMagnitude) {
                            frame.scene.camera.eye *= 2.f;
                            auto& planeInstance = frame.scene.meshes[0];
                            planeInstance.modelTransform = glm::scale(glm::mat4(1),glm::vec3(receiverScale));
                            planeInstance.normalTransform = glm::mat3(1.f/receiverScale);
                            for (auto& light : frame.scene.pointLights) {
                                light.worldPosition = glm::vec3(-3,4,2)*receiverScale;
                                light.sourceIntensity = glm::vec3(34.f*receiverScale*receiverScale);
                            }
                        }
                        frame.quality.ssaa = 1;
                        render();
                        const auto receiverLit = read();
                        save("receiver-clear.png",receiverLit);
                        frame.features.shadows = frame.features.rayTracing = true;
                        frame.scene.meshes[0].castShadow = true;
                        render();
                        const auto receiver = read();
                        save("receiver.png",receiver);
                        auto selfShadow = [&](int p) { return receiver[p*4]+12 < receiverLit[p*4]; };
                        int totalDark=0,samples=0,tops=0,isolated=0;
                        const auto& cam = frame.scene.camera;
                        for (int y=0; y<240; ++y) for (int x=0; x<320; ++x) {
                            const int p=320*y+x;
                            totalDark+=selfShadow(p);
                            if (!x || !y || x==319 || y==239) continue;
                            const auto d=cam.right*((x+.5f-160.f)*.104f/320.f)
                                + cam.up*((119.5f-y)*.078f/240.f)-cam.backward*.1f;
                            if (d.y>=0) continue;
                            const float h=.5f*frame.scene.meshes[0].materialOverride->displacementMagnitude;
                            const auto world=(cam.eye+d*((h-cam.eye.y)/d.y))/receiverScale;
                            const auto cell=glm::vec2((world.x+2.5f)/5.f,(world.z+3.f)/6.f)*8.f;
                            const auto local=glm::fract(cell);
                            if (cell.x<0 || cell.y<0 || cell.x>=8 || cell.y>=8 ||
                                !((int(cell.x)+int(cell.y))&1) || local.x<.2f || local.x>.8f ||
                                local.y<.2f || local.y>.8f) continue;
                            ++samples;
                            if (!selfShadow(p)) continue;
                            ++tops;
                            if (!selfShadow(p-1) && !selfShadow(p+1) &&
                                !selfShadow(p-320) && !selfShadow(p+320)) ++isolated;
                        }
                        std::printf("[Ray shadow] samples=%d tops=%d isolated=%d dark=%d\n",
                                    samples,tops,isolated,totalDark);
                        if (!control && (samples<2000 || tops || isolated))
                            throw std::runtime_error("BVH acne check failed");
                        if (!control && !defaultMagnitude) {
                            checkCrease(save);
                            // Unit-scale stage, default magnitude. A 0.4-wide box
                            // rests on the flat displaced floor, hidden from camera.
                            auto& source = plane->material;
                            auto& data = source.displacementPixels.data;
                            std::fill(data.begin(),data.end(),255);
                            source.MarkRuntimeDirty();
                            auto& floor = *frame.scene.meshes[0].materialOverride;
                            floor.displacementCenter = 1.f;
                            floor.displacementMagnitude = 4.f;
                            floor.runtimeRevision = source.RuntimeRevision();
                            render();
                            const auto clear = read();
                            FRenderMeshInstance box;
                            box.mesh = cube.get();
                            box.materialOverride = ResolveRenderMaterial(cube->material);
                            box.materialOverrideIdentity = box.objectIdentity = 2;
                            box.rasterVisible = false;
                            box.castShadow = true;
                            box.modelTransform = glm::scale(glm::translate(glm::mat4(1),glm::vec3(0,.2f,0)),glm::vec3(.25f));
                            box.normalTransform = glm::mat3(4);
                            frame.scene.meshes.push_back(box);
                            frame.features.shadows = frame.features.rayTracing = true;
                            render();
                            render();
                            const auto contact = read();
                            save("contact.png",contact);
                            int dark=0;
                            for (size_t p=0; p<clear.size(); p+=4)
                                if (contact[p]+40<clear[p]) ++dark;
                            std::printf("[Ray contact] shadowed=%d\n",dark);
                            if (dark<100) throw std::runtime_error("box contact lost to bias");
                        }
                    }
                }
                if (tessProbe && !stress && !moving && !bvhProbe && !mirrorProbe) {
                    if (!stats.shadowDrawCalls) throw std::runtime_error("missing tessellated shadow pass");
                    const auto root = std::filesystem::u8path(output);
                    auto save = [&](const char* file, const std::vector<std::uint8_t>& image) {
                        if (!stbi_write_png((root/file).string().c_str(),320,240,4,image.data(),320*4))
                            throw std::runtime_error("tessellation capture failed");
                    };
                    save("lit.png", pixels);
                    // Isolate the cast shadow by hiding the caster only from
                    // camera draws. The receiver and lighting stay identical.
                    frame.scene.meshes[1].rasterVisible = false;
                    frame.scene.visibleMeshIndices.resize(1);
                    render();
                    auto displaced = read();
                    save("shadow.png", displaced);
                    // This map is now used exclusively by the shadow pass.
                    const auto warm = renderer.Stats().materialTextureUploads;
                    render();
                    render();
                    const auto steady = renderer.Stats().materialTextureUploads;
                    std::printf("[Tessellation residency] warm=%llu steady=%llu\n",
                                static_cast<unsigned long long>(warm), static_cast<unsigned long long>(steady));
                    if (warm < 2 || steady != warm)
                        throw std::runtime_error("shadow-only height map re-uploaded");
                    frame.scene.meshes[1].materialOverride->displacementMagnitude = 0;
                    render();
                    auto flatCaster = read();
                    save("flat-shadow.png", flatCaster);
                    int changed = 0;
                    for (size_t p=0; p<displaced.size(); p+=4)
                        if (std::abs(int(displaced[p])-int(flatCaster[p])) > 12) ++changed;
                    std::printf("[Tessellation shadow] %s changed=%d\n", tessPoint ? "point" : "sun", changed);
                    if (changed < 80) throw std::runtime_error("missing displaced shadow");
                    // Remove the sphere. Compare the lit, flat tops of raised
                    // checks to the same displaced receiver with shadows off.
                    frame.scene.meshes.resize(1);
                    render();
                    const auto receiver = read();
                    save("receiver.png", receiver);
                    frame.features.shadows = false;
                    render();
                    const auto lit = read();
                    save("unshadowed.png", lit);
                    auto dark = [&](int p) { return receiver[p*4]+12 < lit[p*4]; };
                    int samples=0, darkTops=0, isolated=0;
                    const auto& cam = frame.scene.camera;
                    for (int y=1; y<239; ++y) for (int x=1; x<319; ++x) {
                        const auto ray = cam.right*((x+.5f-160.f)*.104f/320.f)
                                       + cam.up*((119.5f-y)*.078f/240.f) - cam.backward*.1f;
                        if (ray.y >= 0) continue;
                        const auto world = cam.eye + ray*((.095f-cam.eye.y)/ray.y);
                        const auto cell = glm::vec2((world.x+2.5f)/5.f,(world.z+3.f)/6.f)*8.f;
                        const auto local = glm::fract(cell);
                        if (cell.x<0 || cell.y<0 || cell.x>=8 || cell.y>=8 ||
                            !((int(cell.x)+int(cell.y))&1) || local.x<.2f || local.x>.8f ||
                            local.y<.2f || local.y>.8f) continue;
                        ++samples;
                        const int p=y*320+x;
                        if (!dark(p)) continue;
                        ++darkTops;
                        if (!dark(p-1) && !dark(p+1) && !dark(p-320) && !dark(p+320)) ++isolated;
                    }
                    std::printf("[Tessellation acne] samples=%d dark=%d isolated=%d\n",samples,darkTops,isolated);
                    if (samples<2000 || isolated>2 || darkTops>samples/1000)
                        throw std::runtime_error("displaced checker self-shadow acne");

                    checkCrease(save);
                }
                if (sun && !tessProbe && !app.VulkanDevice()) {
                    frame.scene.directionalLights.clear();
                    frame.scene.pointLights = {{{6,8,2}, glm::vec3(1.f)}};
                    frame.scene.usesDefaultPointLight = true;
                    render();
                    if (read() != pixels) throw std::runtime_error("GL sun-only scene lost its default point light");
                }
                if (sun && !tessProbe && app.VulkanDevice()) {
                    const auto root = std::filesystem::u8path(output);
                    const auto save = [&](const char* file, const std::vector<std::uint8_t>& rgba) {
                        if (!stbi_write_png((root/file).string().c_str(),320,240,4,rgba.data(),320*4))
                            throw std::runtime_error("sun PNG write failed");
                    };
                    save("raster.png", pixels);
                    if (!stats.shadowDrawCalls) throw std::runtime_error("missing sun depth pass");
                    frame.features.rayTracing = true;
                    render();
                    const auto ray = read();
                    save("ray.png", ray);
                    if (!renderer.Stats().rayDispatches || renderer.Stats().shadowDrawCalls != stats.shadowDrawCalls)
                        throw std::runtime_error("sun did not use ray visibility");
                    frame.scene.directionalLights.front().castShadows = false;
                    render();
                    const auto lit = read();
                    frame.features.rayTracing = false;
                    render();
                    const auto unshadowed = read();
                    int litPeak = 0;
                    for (size_t i = 0; i < lit.size(); ++i)
                        litPeak = std::max(litPeak, std::abs(int(lit[i])-unshadowed[i]));
                    std::printf("[Sun] disabled peak=%d\n", litPeak);
                    unsigned changed = 0, shadowed = 0;
                    double errorSum = 0;
                    for (size_t i = 0; i < ray.size(); i += 4) {
                        int peak = 0;
                        for (int c = 0; c < 3; ++c) {
                            const int delta = std::abs(int(pixels[i+c])-ray[i+c]);
                            errorSum += delta;
                            peak = std::max(peak, delta);
                        }
                        if (peak > 8) ++changed;
                        if (lit[i] > ray[i]+32 && lit[i] > pixels[i]+32) ++shadowed;
                    }
                    const double mean = errorSum / (320*240*3);
                    std::printf("[Sun] mean=%.4f above8=%u common-shadow=%u\n", mean, changed, shadowed);
                    if (litPeak > 1 || mean > 2.0 || changed > 320*240*0.03 || shadowed < 1000)
                        throw std::runtime_error("directional shadow comparison failed");
                    frame.scene.directionalLights.front().castShadows = true;
                    frame.scene.directionalLights.push_back({glm::vec3(0,-1,0), glm::vec3(.25f), true});
                    render();
                    const auto two = read();
                    frame.features.rayTracing = true;
                    render();
                    const auto twoRay = read();
                    frame.scene.directionalLights.back().castShadows = false;
                    render();
                    if (twoRay == ray || twoRay != read()) throw std::runtime_error("second ray sun incorrectly shadowed");
                    frame.features.rayTracing = false;
                    render();
                    if (two == pixels || read() != two) throw std::runtime_error("second sun did not light without shadowing");
                    frame.scene.pointLights.push_back({glm::vec3(0,3,1), glm::vec3(5)});
                    render();
                    const auto mixed = read();
                    if (mixed == two) throw std::runtime_error("point and sun do not coexist");
                    frame.features.rayTracing = true;
                    renderer.InjectNextRayReconstructionFailureForTesting();
                    render();
                    if (read() != mixed) throw std::runtime_error("same-frame fallback lost the cube or sun shadow");
                    frame.features.rayTracing = false;
                    frame.scene.directionalLights.front().castShadows = false;
                    render();
                    if (read() == mixed) throw std::runtime_error("point mask suppressed sun mask");

                    // A caster outside the camera frustum must still darken the visible receiver.
                    frame.scene = scene;
                    frame.scene.meshes.resize(2);
                    frame.scene.visibleMeshIndices = {0};
                    auto& offscreenCaster = frame.scene.meshes[1];
                    offscreenCaster.modelTransform = glm::translate(offscreenCaster.modelTransform,
                        -frame.scene.directionalLights.front().direction * 8.f);
                    offscreenCaster.rasterVisible = IsRenderMeshVisible(frame.scene.camera, offscreenCaster);
                    if (offscreenCaster.rasterVisible) throw std::runtime_error("offscreen sun caster remained in camera frustum");
                    frame.features.rayTracing = false;
                    frame.features.shadows = true;
                    render();
                    const auto offscreenShadow = read();
                    offscreenCaster.castShadow = false;
                    render();
                    const auto withoutOffscreenShadow = read();
                    int offscreenShadowPixels = 0;
                    for (size_t i = 0; i < offscreenShadow.size(); i += 4)
                        if (int(withoutOffscreenShadow[i]) - int(offscreenShadow[i]) > 8) ++offscreenShadowPixels;
                    std::printf("[Sun offscreen caster] shadowed=%d\n", offscreenShadowPixels);
                    if (offscreenShadowPixels < 20) throw std::runtime_error("offscreen caster failed to shadow receiver");
                    offscreenCaster.castShadow = true;
                    offscreenCaster.maxDrawDistance = .1f;
                    render();
                    if (read() != withoutOffscreenShadow || frame.scene.meshes.size() != 2)
                        throw std::runtime_error("distance-culled sun caster left a shadow");
                    std::printf("[Sun distance culling] shadow removed, ray instance retained\n");

                    // The sun faces away from the primary surface. Only a hit
                    // on the large receiver behind the eye can return red.
                    scene.meshes.clear();
                    scene.visibleMeshIndices.clear();
                    scene.camera = FRenderCamera{};
                    scene.environment.horizon = scene.environment.zenith = glm::vec3(0);
                    scene.directionalLights = {{{0,0,1}, {1,0,0}, false}};
                    FResolvedRenderMaterial white;
                    white.roughness = 0.f;
                    add(cube.get(), {0,0,-3}, white, 1);
                    add(cube.get(), {0,0,2}, white, 2);
                    scene.meshes[1].modelTransform = glm::scale(scene.meshes[1].modelTransform, glm::vec3(32,32,1));
                    scene.meshes[1].rasterVisible = false;
                    // A broad blocker behind the primary face intercepts sun
                    // rays returning from the rear receiver, even for diffuse GI.
                    add(cube.get(), {0,0,-5}, white, 3);
                    scene.meshes[2].modelTransform = glm::scale(scene.meshes[2].modelTransform, glm::vec3(48,48,1));
                    scene.meshes[2].rasterVisible = false;
                    scene.visibleMeshIndices.resize(1);
                    frame.scene = scene;
                    frame.features.rayTracing = true;
                    frame.features.shadows = frame.features.rayTracedShadows = true;
                    frame.quality.giSamples = 4;
                    frame.quality.ambientStrength = 0.f;
                    for (bool mirror : {false, true}) {
                        frame.features.rayTracedReflections = mirror;
                        frame.features.rayTracedGI = !mirror;
                        frame.scene.directionalLights[0].castShadows = false;
                        frame.scene.meshes[0].materialOverride->metallic = mirror ? 1.f : 0.f;
                        render();
                        const auto indirect = read();
                        const size_t center = 4u * (120*320+160);
                        if (indirect[center] < 100 || indirect[center+1] > 1)
                            throw std::runtime_error(mirror ? "sun absent from reflection" : "sun absent from GI");
                        frame.scene.directionalLights[0].castShadows = true;
                        render();
                        const auto blocked = read();
                        std::printf("[Sun hit] %s red=%d blocked=%d\n", mirror ? "reflection" : "GI",
                                    indirect[center], blocked[center]);
                        if (blocked[center] > 2)
                            throw std::runtime_error(mirror ? "sun leaked into reflection" : "sun leaked into GI");
                    }
                }
                if (grid && !app.VulkanDevice()) {
                    frame.scene.shadingModel = ERenderShadingModel::Phong;
                    for (auto& instance : frame.scene.meshes) instance.shadingModel = frame.scene.shadingModel;
                    render();
                    if (read() != pixels) throw std::runtime_error("OpenGL PBR fallback differs from Phong");
                }
                if (config == "pbr-on" && app.VulkanDevice()) {
                    if (!map || !map->IsComputeCompiled("RayEffects", 0) || !map->IsComputeCompiled("RayEffects", 1))
                        throw std::runtime_error("missing RT shader permutation");
                    // Compare entire frames with the matching healthy plan-10 path.
                    frame.features.rayTracing = false;
                    render();
                    const auto raster = read();
                    frame.features.rayTracing = true;
                    frame.features.rayTracedGI = true;
                    frame.quality.giSamples = 1;
                    UMesh empty;
                    frame.scene.meshes.emplace_back().mesh = &empty; // ray cache only
                    const auto beforeFailure = renderer.Stats();
                    render();
                    const auto failed = renderer.Stats();
                    if (failed.backendReason.find("has no vertices") == std::string::npos ||
                        failed.shadowDrawCalls != beforeFailure.shadowDrawCalls + 6 || read() != raster)
                        throw std::runtime_error("PBR same-frame raster fallback failed");
                    frame.scene.meshes.pop_back();
                    render();
                    const auto retry = renderer.Stats();
                    if (retry.rayDispatches != failed.rayDispatches + 1 || retry.shadowDrawCalls != failed.shadowDrawCalls ||
                        retry.reconstructionPasses == failed.reconstructionPasses)
                        throw std::runtime_error("PBR ray retry failed");
                    frame.features.rayTracedShadows = frame.features.rayTracedGI = false;
                    render();
                    const auto reflection = read();
                    const auto beforeReconstruction = renderer.Stats();
                    frame.features.rayTracedShadows = frame.features.rayTracedGI = true;
                    renderer.InjectNextRayReconstructionFailureForTesting();
                    render();
                    const auto recovered = renderer.Stats();
                    if (recovered.shadowDrawCalls != beforeReconstruction.shadowDrawCalls + 6 ||
                        recovered.rayDispatches != beforeReconstruction.rayDispatches + 1 ||
                        recovered.reconstructionPasses != beforeReconstruction.reconstructionPasses ||
                        reflection == raster || read() != reflection)
                        throw std::runtime_error("PBR reconstruction fallback lost raster lighting or reflections");
                    frame.backendSelection = FBackendSelection{};
                    render();
                    if (read() != raster || renderer.Stats().rayBackendCalls != recovered.rayBackendCalls)
                        throw std::runtime_error("PBR unavailable backend did not restore raster output");
                    frame.backendSelection = selection;
                    CheckPbrReflectionBlend(frame, *cube, render, read);
                    CheckPbrFurnace(renderer, frame, render, read);
                    std::printf("[PBR fallback] PASS raster, retry, reconstruction with reflections, unavailable backend\n");
                    if (greenUpRay) CheckGreenUpRayHit(frame, *cube, std::filesystem::u8path(output), render, read);
                }
                success = true;
                const auto captureStats = sun ? renderer.Stats() : stats;
                std::printf("[Ray capture] dispatches=%llu reconstruction=%llu frame-index=%u\n",(unsigned long long)captureStats.rayDispatches,(unsigned long long)captureStats.reconstructionPasses,captureStats.temporalFrameIndex);
                renderer.Shutdown();
            } catch(const std::exception& e) {error=e.what(); success=false;}
        });
        FlushRenderingCommands();
        if(success && pixels.size()==320u*240u*4u) {
            const auto root=std::filesystem::u8path(output); std::ofstream bin(root/"scene.bin",std::ios::binary),ppm(root/"scene.ppm",std::ios::binary);
            bin.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()); ppm<<"P6\n320 240\n255\n";
            for(std::size_t i=0;i<pixels.size();i+=4) ppm.write(reinterpret_cast<const char*>(pixels.data()+i),3);
            success=bool(bin)&&bool(ppm);
            if (alpha || materialProbe) success = success && stbi_write_png((root/(config+".png")).string().c_str(),320,240,4,pixels.data(),320*4);
            if (grid) success = success && stbi_write_png((root/"grid.png").string().c_str(),320,240,4,pixels.data(),320*4);
        } else if(success) {success=false; error="invalid readback size";}
        loop.Exit(); started=false; const auto validation=app.VulkanValidationMessageCount();
        if(validation) {success=false; error="Vulkan validation messages";}
        std::printf("[Ray capture] %s validation=%u %s\n",success ? "PASS":"FAIL",validation,error.c_str()); return success ? 0 : 1;
    } catch(const std::exception& e) {
        if(!started && requestedVulkan && VulkanDeviceUnavailable(app)) {
            std::printf("SKIP: %s\n",e.what()); try{loop.Exit();}catch(...){} return 0;
        }
        if(started) try{loop.Exit();}catch(...){} std::fprintf(stderr,"ray capture failed: %s\n",e.what()); return 1;
    }
}

static int RunVulkanRayCounters(int argc, char** argv) {
    std::string deviceName;
    for(int i=2;i<argc;++i) {
        const std::string arg(argv[i]);
        if(arg.rfind("--device=",0)==0) deviceName=arg.substr(9);
        else {std::fprintf(stderr,"unknown ray counter argument: %s\n",arg.c_str()); return 2;}
    }
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread",1,"Render thread mode")->Set("1");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device","","Vulkan device")->Set(deviceName.c_str());
    FVulkanSmokeApp app;
    if(!app.Init(96,64,"Vulkan ray counter gate")) {
        if(VulkanDeviceUnavailable(app)) {std::printf("SKIP: Vulkan backend unavailable\n"); return 0;}
        return 1;
    }
    if(app.RHIBackend()!=ERHIBackend::Vulkan) {
        if(VulkanDeviceUnavailable(app)) {std::printf("SKIP: Vulkan backend unavailable\n"); return 0;}
        std::fprintf(stderr,"ray counter gate fell back to OpenGL\n"); return 1;
    }
    FEngineLoop loop; bool started=false;
    std::unique_ptr<FSceneRenderer> renderer;
    std::unique_ptr<FRHITexture> image;
    std::unique_ptr<FRenderTarget> target;
    auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.12f)));
    FSceneRenderFrame frame; frame.targetWidth=96; frame.targetHeight=64;
    frame.scene.camera.nearDistance=.1f; frame.scene.camera.left=-.1f; frame.scene.camera.rightPlane=.1f;
    frame.scene.camera.bottom=-.0666667f; frame.scene.camera.top=.0666667f;
    for(unsigned i=0;i<100;++i) {
        FRenderMeshInstance instance; instance.mesh=mesh.get(); instance.objectIdentity=i+1;
        instance.materialOverrideIdentity=1; instance.materialOverride=FResolvedRenderMaterial{};
        instance.modelTransform=glm::translate(glm::mat4(1),glm::vec3((int(i%10)-5)*.20f,(int(i/10)-5)*.20f,-5.f));
        instance.normalTransform=glm::mat3(1);
        frame.scene.visibleMeshIndices.push_back(frame.scene.meshes.size()); frame.scene.meshes.push_back(std::move(instance));
    }
    frame.scene.pointLights={{glm::vec3(-2,3,-3),glm::vec3(30)}};
    frame.features.rayTracing=false; frame.features.rayTracedGI=false;
    frame.features.rayTracedReflections=false; frame.features.rayTracedTranslucency=false;
    frame.quality.features=frame.features; frame.quality.shadowSamples=1; frame.quality.shadowSoftness=0.f;
    frame.result=std::make_shared<bool>(false);
    std::string error; bool okay=true;
    try {
        if(loop.Init(app)!=0) throw std::runtime_error("engine initialization failed"); started=true;
        if (const int status=CheckRequestedVulkan(app, true, &loop); status>=0) return status;
        if(!IsRenderingThreadRunning()) throw std::runtime_error("ray counter gate requires the render thread");
        frame.backendSelection=app.RayTracingBackendSelection();
        if(frame.backendSelection.selected!=ERayBackendKind::Vulkan)
            throw std::runtime_error("Vulkan RHI did not select the Vulkan ray backend");
        SubmitRenderingCommand("InitRayCounters",[&] {
            try {
                auto* device=app.VulkanDevice(); renderer=std::make_unique<FSceneRenderer>(*device); renderer->Init();
                FRHITextureDesc desc; desc.width=96; desc.height=64; desc.format=ERHIPixelFormat::RGBA8; desc.renderTarget=true;
                image=device->CreateTexture(desc); if(!image) throw std::runtime_error("counter target allocation failed");
                target=std::make_unique<FRenderTarget>(FRenderTarget::ExternalTexture(*image,device->ContextGeneration()));
                frame.target=target.get();
            } catch(const std::exception& e) {error=e.what(); okay=false;}
        });
        FlushRenderingCommands();
        const auto run=[&](int count) {
            SubmitRenderingCommand("RayCounterFrames",[&] {
                try {
                    for(int i=0;i<count && okay;++i) {
                        if(!app.VulkanDevice()->BeginFrame()) throw std::runtime_error("counter frame unavailable");
                        renderer->RenderFrame_RenderThread(nullptr,frame);
                        app.VulkanDevice()->PresentRendered();
                        if(!*frame.result) throw std::runtime_error("counter frame failed");
                    }
                } catch(const std::exception& e) {error=e.what(); okay=false;}
            });
            FlushRenderingCommands();
        };
        if(okay) run(120);
        FWorldRendererStats off;
        if(okay) off=renderer->Stats();
        if(okay && (off.rayFactoryCalls || off.rayBackendInitializations || off.rayBackendCalls ||
           off.rayResourceAllocations || off.rayReleasedResources || off.raySceneUploads || off.rayDraws ||
           off.rayDispatches || off.rayMemoryBarriers || off.raySceneUploadAttempts || off.rayBLASUploadAttempts ||
           off.rayInstanceUploadAttempts || off.rayMaterialUploadAttempts || off.rayOutputAllocationAttempts ||
           off.rayBufferUploadCalls || off.rayTextureUploadCalls || off.rayBLASUploads || off.rayInstanceUploads ||
           off.rayMaterialUploads || off.rayOutputAllocations || off.liveRayOutputTextures || off.liveRayBLAS)) {
            okay=false; error="RT-off ray counters were nonzero";
        }
        if(okay) {
            frame.features.rayTracing=true; frame.quality.features=frame.features; run(4);
        }
        FWorldRendererStats warm;
        if(okay) warm=renderer->Stats();
        if(okay && (warm.activeRayBackend!=ERayBackendKind::Vulkan || warm.rayBLASUploads!=1 || warm.liveRayBLAS!=1 || warm.rayDispatches!=4 ||
            warm.instancesDrawn-off.instancesDrawn!=400)) {
            okay=false; error="shared scene did not produce one BLAS and one dispatch per frame";
        }
        if(okay) {
            mesh->vertices[0].position.x+=.01f;
            mesh->MarkGeometryDirty();
            run(1);
        }
        FWorldRendererStats edited;
        if(okay) edited=renderer->Stats();
        if(okay && (edited.rayBLASUploads!=2 || edited.rayDispatches!=5 || edited.rayBufferUploadCalls<=warm.rayBufferUploadCalls)) {
            okay=false; error="mesh revision did not reupload BLAS and dispatch";
        }
        if(okay) run(3);
        FWorldRendererStats stable;
        if(okay) stable=renderer->Stats();
        if(okay && (stable.rayBLASUploads!=2 || stable.rayDispatches!=8)) {
            okay=false; error="BLAS upload or dispatch count changed unexpectedly after mesh edit";
        }
        SubmitRenderingCommand("ShutdownRayCounters",[&] {
            if(renderer) renderer->Shutdown();
            target.reset(); image.reset(); renderer.reset();
            if(app.VulkanDevice()) app.VulkanDevice()->WaitIdle();
        });
        FlushRenderingCommands();
        loop.Exit(); started=false; const auto validation=app.VulkanValidationMessageCount();
        if(validation) {okay=false; error="Vulkan validation messages";}
        std::printf("[Vulkan ray counters] %s off-frames=120 instances=100 blas=%llu after-edit=%llu dispatches=%llu validation=%u off-dispatches=%llu backend=%s %s\n",
            okay ? "PASS":"FAIL",(unsigned long long)warm.rayBLASUploads,(unsigned long long)edited.rayBLASUploads,
            (unsigned long long)stable.rayDispatches,validation,(unsigned long long)off.rayDispatches,
            RayBackendName(warm.activeRayBackend),error.c_str());
        return okay ? 0 : 1;
    } catch(const std::exception& e) {
        if(!started && VulkanDeviceUnavailable(app)) {std::printf("SKIP: %s\n",e.what()); try{loop.Exit();}catch(...){} return 0;}
        if(started) {
            SubmitRenderingCommand("CleanupRayCounters",[&] {if(renderer) renderer->Shutdown(); target.reset(); image.reset(); renderer.reset();});
            FlushRenderingCommands(); try{loop.Exit();}catch(...){}
        }
        std::fprintf(stderr,"Vulkan ray counter gate failed: %s\n",e.what()); return 1;
    }
}

namespace PostProcessTest {
using Type = EPostProcessFilter;
using Loc = EPostProcessLocation;
using Filter = FPostProcessFilterSettings;
constexpr int W = 13, H = 9;
using Image = std::array<glm::vec3, W*H>;

static Image Reference(const Image& source, const Filter& f) {
    Image result;
    for (int y=0; y<H; ++y) for (int x=0; x<W; ++x) {
        const auto tap = [&](int dx,int dy) {
            return source[std::clamp(y+dy,0,H-1)*W + std::clamp(x+dx,0,W-1)];
        };
        const auto c = tap(0,0);
        const float luma = glm::dot(c,glm::vec3(.2126f,.7152f,.0722f));
        glm::vec3 v(0);
        switch (f.Type) {
        case Type::Negative: v = 1.f - c; break;
        case Type::Grayscale: v = glm::vec3(luma); break;
        case Type::Threshold: v = glm::vec3(luma >= f.Params ? 1.f : 0.f); break;
        case Type::Posterize: v = glm::floor(c*f.Params)/f.Params; break;
        case Type::BoxBlur:
        case Type::Sharpen:
            for (int j=-1;j<=1;++j) for (int i=-1;i<=1;++i) v += tap(i,j);
            v = f.Type==Type::BoxBlur ? v/9.f : 10.f*c-v;
            break;
        case Type::GaussianBlur: {
            // Independent full 2D convolution and one final blend.
            double sum=0;
            const int r=static_cast<int>(std::ceil(f.Params));
            for (int j=-r;j<=r;++j) for (int i=-r;i<=r;++i) {
                double w=std::exp(-16.7*(i*i+j*j)/(f.Params*f.Params));
                v += tap(i,j)*static_cast<float>(w);
                sum += w;
            }
            v /= static_cast<float>(sum);
            break;
        }
        case Type::Median:
            for (int k=0;k<3;++k) {
                float samples[9];
                for (int i=0;i<9;++i) samples[i]=tap(i%3-1,i/3-1)[k];
                std::sort(samples,samples+9);
                v[k]=samples[4];
            }
            break;
        case Type::SobelEdge: {
            const auto gx=tap(1,-1)+2.f*tap(1,0)+tap(1,1)-tap(-1,-1)-2.f*tap(-1,0)-tap(-1,1);
            const auto gy=tap(-1,1)+2.f*tap(0,1)+tap(1,1)-tap(-1,-1)-2.f*tap(0,-1)-tap(1,-1);
            v=glm::sqrt(gx*gx+gy*gy);
            break;
        }
        case Type::Emboss: v=tap(1,0)-tap(-1,0)+.5f; break;
        }
        result[y*W+x]=glm::mix(c,v,f.Weight);
    }
    return result;
}

// Exercise the production graph and inspect only the final LDR target.
// Synthetic linear HDR keeps emitter radiance and metering deterministic.
static void Effects(FVulkanSmokeApp& app, const std::filesystem::path& folder) {
    std::string error;
    std::filesystem::create_directories(folder);
    SubmitRenderingCommand("PostProcessEffects", [&] {
        try {
            auto* vk = app.VulkanDevice();
            auto gl = vk ? nullptr : CreateRHIDevice(ERHIBackend::OpenGL, app.ContextGeneration(), error);
            FRHIDevice* device = vk ? static_cast<FRHIDevice*>(vk) : gl.get();
            if (!device) throw std::runtime_error("Missing effects device");
            FSceneRenderer renderer(*device);
            renderer.Init();
            FRenderScene scene;
            auto& pp = scene.postProcessSettings;
            const auto render = [&](const std::string& name, int width, int height, const auto& pixel, bool copy = false) {
                std::vector<glm::vec4> upload(width * height);
                for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x)
                    upload[(vk ? y : height - 1 - y) * width + x] = glm::vec4(pixel(x,y), 1.f);
                FRHITextureDesc desc;
                desc.width = width; desc.height = height; desc.renderTarget = true;
                auto target = device->CreateTexture(desc);
                desc.format = ERHIPixelFormat::RGBA32F; desc.renderTarget = false;
                desc.initialData = upload.data(); desc.minFilter = desc.magFilter = ERHITextureFilter::Linear;
                auto input = device->CreateTexture(desc);
                if (!input || !target) throw std::runtime_error("Effect texture creation failed");
                FRenderQuality quality;
                quality.features.rayTracing = false;
                std::cerr << "[Effect] " << name << '\n';
                if (vk && !vk->BeginFrame()) throw std::runtime_error("Effect frame unavailable");
                const bool ok = renderer.RenderFinalForComparison(scene, *target, quality, error, copy, input.get());
                if (vk) { vk->PresentRendered(); vk->WaitIdle(); }
                if (!ok) throw std::runtime_error(error);
                FRHIReadbackResult pixels;
                device->ReadbackTexture(*target, [&](FRHIReadbackResult&& r){ pixels = std::move(r); });
                device->FlushReadbacks();
                if (!pixels.ok || pixels.bytes.size() != width * height * 4) throw std::runtime_error("Effect readback failed");
                if (!stbi_write_png((folder / (name + ".png")).string().c_str(), width, height, 4, pixels.bytes.data(), width*4))
                    throw std::runtime_error("Effect capture failed");
                std::cerr << "[Effect PASS] " << name << '\n';
                return pixels.bytes;
            };
            constexpr int emitterY = 43; // Mirror row 117 must have no halo.
            const auto emitter = [](float radiance) {
                return [=](int x, int y) {
                    const int dx = x - 128, dy = y - emitterY;
                    return glm::vec3(dx*dx + dy*dy <= 100 ? radiance : 0.f);
                };
            };
            const auto off = render("bloom-off", 257, 161, emitter(8.f));
            pp.BloomIntensity = 2.f;
            pp.BloomSize = 8.f;
            const auto on = render("bloom-on", 257, 161, emitter(8.f));
            int previous = 256;
            for (int r : {12, 16, 24, 40, 64}) {
                const int index = (emitterY*257 + 128 + r)*4;
                std::cerr << "Bloom r=" << r << " value=" << int(on[index]) << '\n';
                if (off[index] || on[index] >= previous) throw std::runtime_error("Bloom radial profile");
                previous = on[index];
            }
            const auto bright = render("bloom-1.2", 257, 161, emitter(1.2f));
            const auto dim = render("bloom-0.3", 257, 161, emitter(.3f));
            pp.SetExposureBiasEV(2.f);
            const auto boosted = render("bloom-boost", 257, 161, emitter(.3f));
            const int halo = (emitterY*257 + 140)*4;
            if (on[((160-emitterY)*257 + 140)*4]) throw std::runtime_error("Bloom Y orientation");
            if (bright != boosted || !bright[halo] || dim[halo]) throw std::runtime_error("Bloom threshold exposure");
            render("bloom-tiny", 1, 1, emitter(1.f));
            pp.Filters = {{Type::Grayscale,Loc::BeforeTonemap,1.f}};
            const auto red = [=](int x, int y) { return emitter(4.f)(x,y) * glm::vec3(1,0,0); };
            const auto gray = render("bloom-gray", 257, 161, red);
            if (!gray[halo] || gray[halo] != gray[halo+1] || gray[halo] != gray[halo+2])
                throw std::runtime_error("BeforeTonemap grayscale must include the bloom halo");
            // A grayscale input is unchanged by Grayscale. The materialized
            // prefix must leave the same +2 EV threshold result on both paths.
            if (render("bloom-gray-boost", 257, 161, emitter(.3f)) != boosted)
                throw std::runtime_error("Bloom exposed the filtered scene twice");
            pp.Filters = {{Type::GaussianBlur,Loc::BeforeTonemap,1.f,1.f},
                          {Type::Grayscale,Loc::BeforeTonemap,1.f}};
            const auto suffix = render("bloom-gray-suffix", 257, 161, red);
            if (!suffix[halo] || suffix[halo] != suffix[halo+1] || suffix[halo] != suffix[halo+2])
                throw std::runtime_error("Bloom skipped the HDR point suffix");
            pp = {};
            pp.ExposureMethod = EExposureMethod::AutoHistogram;
            pp.SetExposureBiasEV(.5f);
            const auto metered = [](float value) {
                return [=](int x, int y) {
                    // Sparse tails must be removed by percentile trimming.
                    if (y >= 9 && y <= 13 && x >= 3 && x <= 8) return glm::vec3(.004f);
                    if (y >= 9 && y <= 13 && x >= 28 && x <= 33) return glm::vec3(32.f);
                    return glm::vec3(value);
                };
            };
            const auto checkExposure = [&](const std::string& name, float value, float ev, int w = 37, int h = 23) {
                scene.viewTimeSeconds += .25;
                const auto pixels = render(name, w, h, metered(value));
                const float linear = value * std::exp2(pp.GetExposureBiasEV() - ev);
                const float c = ACESFitted(glm::vec3(linear)).x;
                const int expected = int(std::lround(255.f * (c <= .0031308f ? 12.92f*c : 1.055f*std::pow(c, 1.f/2.4f)-.055f)));
                const int actual = pixels[(w*h/2)*4];
                std::cerr << name << " EV=" << ev << " expected=" << expected << " actual=" << actual << '\n';
                if (std::abs(expected - actual) > 1) throw std::runtime_error("Exposure mismatch: " + name);
            };
            // Exact log-bin centers avoid approximating bucket interpolation in the CPU oracle.
            const float dark = std::exp2(-10.f + 15.f * (30.f/63.f)), brightScene = 1.f;
            if (vk) {
                const auto advance = [](float old, float target, float speed) {
                    const double delta = target - old;
                    if (std::abs(delta) > 1.5)
                        return old + std::clamp(target - old, -.25f * speed, .25f * speed);
                    if (!speed) return old;
                    const double m = (speed / 90.0) / (1.0 - std::exp2(-speed / 60.0));
                    return static_cast<float>(old + delta * (1.0 - std::exp2(-.25 * speed)) * m);
                };
                float adapted = std::log2(dark/.18f);
                checkExposure("exposure-0", dark, adapted);
                for (int i = 1; i <= 8; ++i) {
                    const float target = std::log2(brightScene/.18f);
                    adapted = advance(adapted, target, pp.SpeedUp);
                    checkExposure("exposure-" + std::to_string(i), brightScene, adapted);
                }
                for (int i = 1; i <= 12; ++i) {
                    const float target = std::log2(dark/.18f);
                    adapted = advance(adapted, target, pp.SpeedDown);
                    checkExposure("down-" + std::to_string(i), dark, adapted);
                }
                checkExposure("resize", brightScene, std::log2(brightScene/.18f), 1, 1);
                checkExposure("resize-back", dark, std::log2(dark/.18f));
                ++scene.worldHistoryId;
                checkExposure("new-world", brightScene, std::log2(brightScene/.18f));
                pp.AutoExposureMinEV = 0.f;
                pp.AutoExposureMaxEV = 1.f;
                // New limits must not snap history into the new range.
                const float transition = advance(std::log2(brightScene/.18f), 1.f, pp.SpeedDown);
                checkExposure("range-change", brightScene, transition);
                pp.SpeedDown = 0.f;
                checkExposure("zero-speed", brightScene, transition);
                pp.SpeedDown = 1.f;
                ++scene.worldHistoryId;
                checkExposure("max-clamp", brightScene, 1.f);
                ++scene.worldHistoryId;
                checkExposure("min-clamp", dark, 0.f);
                pp.AutoExposureMinEV = pp.AutoExposureMaxEV = -1.5f;
                pp.BloomIntensity = 2.f;
                pp.BloomSize = 8.f;
                if (render("bloom-auto", 257, 161, emitter(.3f)) != bright)
                    throw std::runtime_error("Bloom auto exposure mismatch");
                pp.Filters = {{Type::Threshold,Loc::BeforeTonemap,1.f,.5f},{Type::GaussianBlur,Loc::BeforeTonemap,.5f,4.f}};
                const auto automatic = render("filter-auto", 37, 23, metered(.2f));
                pp.ExposureMethod = EExposureMethod::Manual;
                pp.SetExposureBiasEV(2.f);
                if (render("filter-manual", 37, 23, metered(.2f)) != automatic)
                    throw std::runtime_error("Auto exposure HDR filter mismatch");
            } else {
                checkExposure("fallback-1", dark, 0.f);
                checkExposure("fallback-2", brightScene, 0.f);
            }
            pp = {};
            const auto diagonal = [](int x, int y) {
                return glm::vec3(3*x >= 5*y - 2 ? .55f : .035f);
            };
            const auto edge = render("fxaa-off", 97, 59, diagonal);
            pp.bFXAA = true;
            const auto aa = render("fxaa-on", 97, 59, diagonal);
            const auto energy = [&](const auto& image, const auto& original) {
                int sum = 0;
                for (int y = 1; y < 59; ++y) for (int x = 1; x < 97; ++x) {
                    const int i = 4*(y*97+x);
                    const int dx = image[i] - image[i-4], dy = image[i] - image[i-4*97];
                    sum += dx*dx + dy*dy;
                    if (std::abs(3*x - 5*y + 2) > 40 && image[i] != original[i])
                        throw std::runtime_error("FXAA changed a flat region");
                }
                return sum;
            };
            const int initial = energy(edge, edge), filtered = energy(aa, edge);
            std::cerr << "FXAA gradient energy " << initial << " -> " << filtered << '\n';
            if (filtered >= initial) throw std::runtime_error("FXAA did not soften diagonal");
            if (render("fxaa-copy", 97, 59, diagonal, true) != aa) throw std::runtime_error("FXAA display conversion");
            // ACES maps these to ~0.020 and ~0.044. Linear contrast alone
            // would skip this edge at the 0.05 console minimum.
            const auto darkEdge = [](int x, int y) {
                return glm::vec3(3*x >= 5*y - 2 ? .05f : .03f);
            };
            pp.bFXAA = false;
            const auto darkOff = render("fxaa-dark-off", 97, 59, darkEdge);
            pp.bFXAA = true;
            const auto darkOn = render("fxaa-dark-on", 97, 59, darkEdge);
            const int darkInitial = energy(darkOff, darkOff), darkFiltered = energy(darkOn, darkOff);
            std::cerr << "FXAA dark gradient energy " << darkInitial << " -> " << darkFiltered << '\n';
            if (darkFiltered >= darkInitial) throw std::runtime_error("FXAA skipped dark diagonal");
            pp.Filters = {{Type::GaussianBlur,Loc::AfterTonemap,1.f,1.f}};
            if (render("fxaa-neighbour", 97, 59, diagonal) != aa) throw std::runtime_error("FXAA handoff to near-identity blur");
            pp.BloomIntensity = 1.f;
            pp.ExposureMethod = EExposureMethod::AutoHistogram;
            render("combined-tiny", 1, 1, diagonal);
            render("combined-odd", 37, 23, diagonal);
            renderer.Shutdown();
        } catch (const std::exception& e) { error = e.what(); }
    });
    FlushRenderingCommands();
    if (!error.empty()) throw std::runtime_error(error);
}

static void Run(FVulkanSmokeApp& app) {
    std::string error;
    SubmitRenderingCommand("PostProcessKernels",[&] {
        try {
            auto* vk=app.VulkanDevice();
            auto gl=vk ? nullptr : CreateRHIDevice(ERHIBackend::OpenGL,app.ContextGeneration(),error);
            FRHIDevice* device=vk ? static_cast<FRHIDevice*>(vk) : gl.get();
            if (!device) return;
            FSceneRenderer renderer(*device);
            renderer.Init();
            Image hdr;
            std::array<glm::vec4,W*H> upload;
            for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
                const int i=y*W+x;
                hdr[i]=glm::vec3((i*17)%43,(x*x+y*5)%29,(i*7)%23)/32.f;
                if (std::abs(x-W/2)<=1 && std::abs(y-H/2)<=1) hdr[i]=glm::vec3(.2f);
                upload[(vk ? y : H-1-y)*W+x]=glm::vec4(hdr[i],1.f);
            }
            FRHITextureDesc desc;
            desc.width=W; desc.height=H; desc.renderTarget=true;
            auto target=device->CreateTexture(desc);
            desc.format=ERHIPixelFormat::RGBA32F; desc.renderTarget=false;
            desc.initialData=upload.data(); desc.minFilter=desc.magFilter=ERHITextureFilter::Linear;
            auto input=device->CreateTexture(desc);
            if (!input || !target) throw std::runtime_error("kernel texture creation failed");
            const auto check = [&](const char* name,const std::vector<Filter>& stack,float ev=0.f,
                                   float vignette=0.f,const std::vector<Filter>* expectedStack=nullptr) {
                FRenderScene scene;
                scene.postProcessSettings.Filters=stack;
                scene.postProcessSettings.SetExposureBiasEV(ev);
                scene.postProcessSettings.VignetteIntensity=vignette;
                FRenderQuality quality;
                quality.features.rayTracing=false;
                auto ref=hdr;
                const auto& expectedFilters = expectedStack ? *expectedStack : stack;
                for (auto& c:ref) c*=std::exp2(ev);
                for (const auto& f:expectedFilters) if (f.Location==Loc::BeforeTonemap && f.Weight>0) ref=Reference(ref,f);
                for (int i=0; i<W*H; ++i) {
                    const float dx=2*(i%W)+1-W, dy=2*(i/W)+1-H;
                    const float denom=1.f+2.f*vignette*vignette*(dx*dx+dy*dy)/(W*W+H*H);
                    ref[i]=ACESFitted(ref[i]/(denom*denom));
                }
                for (const auto& f:expectedFilters) if (f.Location==Loc::AfterTonemap && f.Weight>0) ref=Reference(ref,f);
                std::cerr << "[Kernel] " << name << '\n';
                if (vk && !vk->BeginFrame()) throw std::runtime_error("kernel frame unavailable");
                bool ok=renderer.RenderFinalForComparison(scene,*target,quality,error,false,input.get());
                if (vk) { vk->PresentRendered(); vk->WaitIdle(); }
                if (!ok) throw std::runtime_error(error);
                FRHIReadbackResult pixels;
                device->ReadbackTexture(*target,[&](FRHIReadbackResult&& r){ pixels=std::move(r); });
                device->FlushReadbacks();
                if (!pixels.ok || pixels.bytes.size()!=W*H*4) throw std::runtime_error("kernel readback failed");
                int worst=0;
                for (int i=0;i<W*H;++i) for (int c=0;c<3;++c) {
                    const float x=std::clamp(ref[i][c],0.f,1.f);
                    const float srgb=x<=.0031308f ? 12.92f*x : 1.055f*std::pow(x,1.f/2.4f)-.055f;
                    const int expected=static_cast<int>(std::lround(255.f*srgb));
                    const int actual=pixels.bytes[i*4+c];
                    worst=std::max(worst,std::abs(expected-actual));
                    if (worst>1) throw std::runtime_error(std::string(name)+" pixel="+std::to_string(i)+
                        " channel="+std::to_string(c)+" expected="+std::to_string(expected)+" actual="+std::to_string(actual));
                }
                std::cerr << "[Kernel PASS] " << name << " maxLSB=" << worst << '\n';
                return pixels.bytes[(W*H/2)*4];
            };
            constexpr auto before=Loc::BeforeTonemap, after=Loc::AfterTonemap;
            const char* names[]={"Negative","Grayscale","Threshold","Posterize","BoxBlur","GaussianBlur","Median","Sharpen","SobelEdge","Emboss"};
            for (int i=0;i<10;++i) {
                auto t=static_cast<Type>(i);
                const float p=t==Type::Threshold ? .43f : t==Type::GaussianBlur ? 5.5f : 5.f;
                check(names[i],{{t,after,1.f,p}});
                check("half",{{t,after,.5f,p}});
                check("HDR",{{t,before,1.f,p}});
            }
            check("disabled",{{Type::Median,before,0},{Type::Negative,after,0},{Type::Sharpen,after,0}});
            check("mixed",{{Type::Grayscale,after,.4f},{Type::Threshold,before,.6f,.32f},
                {Type::GaussianBlur,before,.5f,4.5f},{Type::BoxBlur,after,.65f},{Type::Negative,after,.7f},
                {Type::Median,before,.8f},{Type::Posterize,before,.5f,7},{Type::Emboss,after,.3f}});
            std::vector<Filter> longList(1024,{Type::Negative,after,.0005f});
            longList[3]={Type::Posterize,after,.75f,5};
            longList[1023]={Type::Threshold,after,.75f,.42f};
            check("long",longList);
            // The central 3x3 has luma 0.2, crossing 0.5 only after +2 EV.
            const Filter threshold{Type::Threshold,before,1,.5f};
            const auto solo=check("EV2Threshold",{threshold},2.f);
            const auto blurred=check("EV2ThresholdBox",{threshold,{Type::BoxBlur,before,1}},2.f);
            if (solo!=blurred || solo<200) throw std::runtime_error("Threshold exposure depends on the next pass");
            check("EV2Vignette",{threshold},2.f,1.f);
            check("EV2Gaussian",{{Type::Negative,before,.25f},{Type::GaussianBlur,before,.5f,5.5f},
                {Type::Median,before,.3f},{Type::Grayscale,before,.4f}},2.f,.7f);

            std::vector<Filter> prefix(9,{Type::Grayscale,before,.1f});
            prefix.back()=threshold;
            prefix.push_back({Type::GaussianBlur,before,.5f,4.5f});
            check("prefix",prefix,2.f);
            // Exercise each long neighbour permutation with a suffix that
            // runs once per output pixel, including Gaussian H and V.
            for (int i=4;i<10;++i) {
                std::vector<Filter> suffix={{static_cast<Type>(i),after,.6f,6.f}};
                suffix.insert(suffix.end(),9,{Type::Grayscale,after,.1f});
                suffix.back()={Type::Negative,after,.25f};
                check("suffix",suffix);
            }
            const float nan=std::numeric_limits<float>::quiet_NaN();
            const float inf=std::numeric_limits<float>::infinity();
            const std::vector<Filter> safe={{Type::GaussianBlur,before,1.f,.00001f},
                {Type::Threshold,before,.3f,.5f},{Type::Posterize,after,.3f,1.f}};
            check("nonfinite",{{Type::GaussianBlur,before,1.f,nan},{Type::Threshold,before,.3f,inf},
                {Type::Negative,before,inf},{Type::Posterize,after,.3f,-inf},{Type::BoxBlur,after,nan}},0,0,&safe);
            const std::vector<Filter> capped={{Type::GaussianBlur,after,1.f,31.f}};
            check("radius",{{Type::GaussianBlur,after,1.f,127.f}},0,0,&capped);
            renderer.Shutdown();
        } catch (const std::exception& e) { error=e.what(); }
    });
    FlushRenderingCommands();
    if (!error.empty()) throw std::runtime_error(error);
}
}

static int RunRHIFinalCompare(int argc, char** argv) {
    std::string sceneName, output, deviceName, postVariant; bool threaded=true, testPostProcessCopy=false;
    for (int i=2;i<argc;++i) {
        const std::string arg(argv[i]);
        if (arg.rfind("--scene=",0)==0) sceneName=arg.substr(8);
        else if (arg.rfind("--output-dir=",0)==0) output=arg.substr(13);
        else if (arg.rfind("--device=",0)==0) deviceName=arg.substr(9);
        else if (arg=="--thread=0") threaded=false;
        else if (arg=="--thread=1") threaded=true;
        else if (arg=="--test-postprocess-copy") testPostProcessCopy=true;
        else if (arg.rfind("--post-variant=",0)==0) postVariant=arg.substr(15);
        else { std::fprintf(stderr,"unknown final comparison argument: %s\n",arg.c_str()); return 2; }
    }
    const std::vector<std::string> scenes={"1","2","3","4a","4at","4b","4bt","4c","5","5d","6","6b","7","7d","7b","8","depth","radius"};
    if (output.empty() || std::find(scenes.begin(),scenes.end(),sceneName)==scenes.end()) {
        std::fprintf(stderr,"final comparison requires a known scene and output-dir\n"); return 2;
    }
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread",1,"Render thread mode")->Set(threaded ? "1":"0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device","","Vulkan device")->Set(deviceName.c_str());
    const bool requestedVulkan = RequestedVulkan();
    FVulkanSmokeApp app;
    if (!app.Init(320,240,"RHI final comparison")) return 1;
    if (requestedVulkan && app.RHIBackend()!=ERHIBackend::Vulkan) {
        if (VulkanDeviceUnavailable(app)) { std::printf("SKIP: Vulkan backend unavailable\n"); return 0; }
        std::fprintf(stderr,"final comparison failed: Vulkan initialization fell back to OpenGL\n"); return 1;
    }
    FEngineLoop loop; bool started=false;
    try {
        if (loop.Init(app)!=0) throw std::runtime_error("engine initialization failed"); started=true;
        if (const int status=CheckRequestedVulkan(app, requestedVulkan, &loop); status>=0) return status;
        if (postVariant == "effects") {
            PostProcessTest::Effects(app, std::filesystem::u8path(output));
            loop.Exit(); started=false;
            if (app.VulkanValidationMessageCount()) throw std::runtime_error("effect validation messages");
            std::printf("[PostProcess effects] PASS\n");
            return 0;
        }
        if (postVariant == "kernels") {
            PostProcessTest::Run(app);
            loop.Exit(); started=false;
            if (app.VulkanValidationMessageCount()) throw std::runtime_error("kernel validation messages");
            std::printf("[PostProcess kernels] PASS\n");
            return 0;
        }
        std::filesystem::create_directories(std::filesystem::u8path(output));
        auto cube=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
        Material material=cube->material;
        const bool forwardAmbientOnly = sceneName=="4at" || sceneName=="4bt";
        const bool textured = forwardAmbientOnly || sceneName=="5" || sceneName=="5d";
        if (textured) {
            material.texWidth=material.texHeight=8; material.texChannels=3; material.texData.resize(8*8*3);
            for(int y=0;y<8;++y) for(int x=0;x<8;++x) for(int c=0;c<3;++c)
                material.texData[(y*8+x)*3+c]=((x+y)&1) ? 230 : 25;
        }
        FResolvedRenderMaterial resolved; resolved.source=&material; resolved.baseColor=glm::vec3(.6f,.3f,.15f);
        resolved.ao = .35f;
        if (sceneName == "1" || sceneName == "2" || sceneName == "3" || sceneName == "5d" || sceneName == "7d") {
            resolved.microOcclusion = 0.0f; // Diffuse-only parity fixtures.
        } else {
            resolved.roughness = sceneName == "6" ? .12f : .22f;
        }
        if (sceneName == "5d") resolved.ao = 0.0f;
        FRenderScene scene;
        if (postVariant == "contrast") scene.postProcessSettings.Contrast = 1.3f;
        else if (postVariant == "saturation") scene.postProcessSettings.Saturation = 0.3f;
        else if (postVariant == "vignette") scene.postProcessSettings.VignetteIntensity = 0.6f;
        else if (postVariant == "world-exposure") scene.postProcessSettings.SetExposureBiasEV(1.0f);
        else if (!postVariant.empty() && postVariant != "fallback-exposure") throw std::runtime_error("unknown post-process variant");
        scene.camera.left=-.65f; scene.camera.rightPlane=.65f; scene.camera.bottom=-.4875f; scene.camera.top=.4875f;
        if (sceneName=="4a" || sceneName=="4at") scene.shadingModel=ERenderShadingModel::Flat;
        else if (sceneName=="4b" || sceneName=="4bt") scene.shadingModel=ERenderShadingModel::Gouraud;
        const int count=sceneName=="2" ? 100 : sceneName=="3" ? 2 : sceneName=="8" ? 1000 : 1;
        for (int i=0;i<count;++i) {
            FRenderMeshInstance instance; instance.mesh=cube.get(); instance.hasBounds=true;
            instance.boundsMin=glm::vec3(-.5f); instance.boundsMax=glm::vec3(.5f);
            const float x=sceneName=="2" ? (i%10-5)*.07f : sceneName=="3" ? (i ? .55f : -.55f) : sceneName=="8" ? (i%25-12)*.09f : 0.f;
            const float y=sceneName=="2" ? (i/10-5)*.07f : sceneName=="8" ? ((i/25)%20-10)*.09f : 0.f;
            const float z=sceneName=="8" ? -5.f-(i/500)*1.0f : -5.f-i*.015f;
            instance.modelTransform=glm::translate(glm::mat4(1),glm::vec3(x,y,z));
            if(sceneName=="3" && i==0) instance.modelTransform=glm::scale(instance.modelTransform,glm::vec3(-.7f,.7f,.7f));
            if(sceneName=="8") instance.modelTransform=glm::scale(instance.modelTransform,glm::vec3(.08f));
            instance.normalTransform=glm::transpose(glm::inverse(glm::mat3(instance.modelTransform)));
            instance.materialOverride=resolved; if(sceneName=="3" && i==1) instance.materialOverride->twoSided=true;
            instance.materialOverrideIdentity=sceneName=="1" || sceneName=="2" || sceneName=="3" ? static_cast<std::uint32_t>(i+1) : 1;
            instance.objectIdentity=static_cast<std::uint32_t>(i+1);
            instance.shadingModel=scene.shadingModel;
            if(textured) instance.uvTiling=glm::vec2(4.f);
            scene.visibleMeshIndices.push_back(scene.meshes.size()); scene.meshes.push_back(std::move(instance));
        }
        if (sceneName == "6") {
            FRenderMeshInstance receiver; receiver.mesh = cube.get(); receiver.hasBounds = true;
            receiver.boundsMin = glm::vec3(-.5f); receiver.boundsMax = glm::vec3(.5f);
            receiver.modelTransform = glm::translate(glm::mat4(1), glm::vec3(0.f, 0.f, -6.2f));
            receiver.modelTransform = glm::scale(receiver.modelTransform, glm::vec3(4.f, 4.f, .2f));
            receiver.normalTransform = glm::transpose(glm::inverse(glm::mat3(receiver.modelTransform)));
            receiver.materialOverride = resolved; receiver.materialOverrideIdentity = 1;
            receiver.objectIdentity = 2; receiver.shadingModel = scene.shadingModel;
            scene.visibleMeshIndices.push_back(scene.meshes.size()); scene.meshes.push_back(std::move(receiver));
        }
        if(sceneName!="6b" && !forwardAmbientOnly) {
            const bool hdrScene = sceneName=="7" || sceneName=="7d";
            const glm::vec3 key = hdrScene ? glm::vec3(-.25f,.30f,-3.4f) : glm::vec3(-2,3,-3);
            scene.pointLights.push_back({key,glm::vec3(hdrScene ? 2.0f : 30.0f)});
            if(sceneName=="radius") scene.pointLights.back().attenuationRadius = 0.01f;
            if(sceneName=="6") scene.pointLights.push_back({glm::vec3(2,1,-4),glm::vec3(15,8,5)});
        }
        if(sceneName=="7" || sceneName=="7d") {
            const auto hdr=std::filesystem::u8path(output)/"fixture.hdr"; std::ofstream file(hdr,std::ios::binary);
            file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
            const unsigned char data[16]={120,80,60,129,30,100,180,129,50,120,40,129,200,150,40,129};
            file.write(reinterpret_cast<const char*>(data),sizeof(data)); file.close(); scene.environment.skyPath=hdr.string();
        } else if(sceneName=="7b") scene.environment.skyPath=(std::filesystem::u8path(output)/"missing.hdr").string();
        FRenderQuality quality; quality.shadingModel=static_cast<int>(scene.shadingModel); quality.features.rayTracing=false;
        if (postVariant == "fallback-exposure") quality.exposureEV = 1.0f;
        quality.depthView=sceneName=="depth";
        quality.shadowMapResolution=256;
        bool success=false; std::string error; std::vector<std::uint8_t> pixels;
        SubmitRenderingCommand("RHIFinalCompare",[&] {
          try {
            std::unique_ptr<FRHIDevice> gl; FRHIDevice* device=app.VulkanDevice();
            if (!device) { gl=CreateRHIDevice(ERHIBackend::OpenGL,app.ContextGeneration(),error); device=gl.get(); }
            if (!device) return;
            FSceneRenderer renderer(*device); renderer.Init();
            FRHITextureDesc desc; desc.width=320; desc.height=240; desc.format=ERHIPixelFormat::RGBA8; desc.renderTarget=true;
            auto target=device->CreateTexture(desc);
            if (!target) { error="final target allocation failed"; renderer.Shutdown(); return; }
            if (app.VulkanDevice() && !app.VulkanDevice()->BeginFrame()) { error="Vulkan frame unavailable"; renderer.Shutdown(); return; }
            success=renderer.RenderFinalForComparison(scene,*target,quality,error,testPostProcessCopy);
            if (app.VulkanDevice()) { app.VulkanDevice()->PresentRendered(); app.VulkanDevice()->WaitIdle(); }
            if(success) {
                auto readback=std::make_shared<FRHIReadbackResult>();
                device->ReadbackTexture(*target,[readback](FRHIReadbackResult&& result) { *readback=std::move(result); });
                device->FlushReadbacks(); success=readback->ok;
                if(success) pixels=std::move(readback->bytes);
                else error=readback->error.empty() ? "final readback did not complete" : readback->error;
            }
            const auto stats=renderer.Stats();
            if(success && sceneName=="8" && (stats.geometryUploads!=1 || stats.hardwareDrawCalls!=1 || stats.instancesDrawn!=1000)) {
                success=false; error="shared mesh did not produce one upload and one 1000-instance draw";
            }
            std::printf("[RHI final scene] uploads=%llu base-draws=%llu instances=%llu\n",(unsigned long long)stats.geometryUploads,(unsigned long long)stats.hardwareDrawCalls,(unsigned long long)stats.instancesDrawn);
            renderer.Shutdown();
          } catch (const std::exception& e) { error=e.what(); success=false; }
        });
        FlushRenderingCommands();
        if(success && pixels.size()==320u*240u*4u) {
            if (forwardAmbientOnly) {
                int darkest = 255, brightest = 0;
                for (int y = 100; y < 140; ++y)
                    for (int x = 140; x < 180; ++x) {
                        const int red = pixels[(y * 320 + x) * 4];
                        darkest = std::min(darkest, red);
                        brightest = std::max(brightest, red);
                    }
                if (brightest - darkest < 15) throw std::runtime_error("forward ambient did not show the checker texture");
                std::printf("[RHI final scene] textured forward ambient red range %d..%d\n", darkest, brightest);
            }
            const auto root=std::filesystem::u8path(output); std::ofstream file(root/"final.bin",std::ios::binary);
            file.write(reinterpret_cast<const char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()));
            success=bool(file) && stbi_write_png((root/"final.png").string().c_str(),320,240,4,pixels.data(),320*4)!=0;
        } else if(success) { success=false; error="final readback size mismatch"; }
        loop.Exit(); started=false; const auto validation=app.VulkanValidationMessageCount();
        if(validation) { success=false; error="Vulkan validation messages"; }
        std::printf("[RHI final comparison] %s validation=%u %s\n",success ? "PASS":"FAIL",validation,error.c_str());
        return success ? 0 : 1;
    } catch(const std::exception& e) {
        if(!started && requestedVulkan && VulkanDeviceUnavailable(app)) { std::printf("SKIP: %s\n",e.what()); try { loop.Exit(); } catch(...) {} return 0; }
        std::fprintf(stderr,"final comparison failed: %s\n",e.what()); if(started) try { loop.Exit(); } catch(...) {} return 1;
    }
}


static void CheckEditorGrid(FRenderThreadTestEditor& editor, FEngineLoop& loop, const std::filesystem::path& root)
{
    FEditorDeletionTestAccess::PrepareGridComparison(editor);
    const auto capture = [&](const std::string& name, int& width, int& height) {
        const std::string path = (root / (name + ".png")).string();
        const auto screenshot = editor.RequestScreenshot(path);
        loop.Tick();
        std::string error;
        if (!editor.FlushScreenshots(screenshot, error))
            throw std::runtime_error("grid screenshot failed: " + error);
        FlushRenderingCommands();
        int channels = 0;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> image(
            stbi_load(path.c_str(), &width, &height, &channels, 4), stbi_image_free);
        if (!image) throw std::runtime_error("invalid grid screenshot: " + path);
        return image;
    };
    for (const auto model : {ERenderShadingModel::Phong, ERenderShadingModel::Flat}) {
        const bool deferred = model == ERenderShadingModel::Phong;
        const std::string name = deferred ? "grid-phong" : "grid-flat";
        const auto rasterPasses = editor.RendererStats().rasterLightingPasses;
        const auto presentations = editor.RendererStats().presentPasses;

        FEditorDeletionTestAccess::ConfigureGridComparison(editor, model, false);
        loop.Tick();
        int width = 0, height = 0;
        const auto off = capture(name + "-off", width, height);
        FEditorDeletionTestAccess::ConfigureGridComparison(editor, model, true);
        int onWidth = 0, onHeight = 0;
        const auto on = capture(name + "-on", onWidth, onHeight);
        if ((editor.RendererStats().rasterLightingPasses > rasterPasses) != deferred ||
            editor.RendererStats().presentPasses < presentations + 2)
            throw std::runtime_error(name + " did not present via the expected renderer");

        int x = 0, y = 0, w = 0, h = 0;
        FEditorDeletionTestAccess::ComparisonRect(editor, x, y, w, h);
        if (width != onWidth || height != onHeight || x < 0 || y < 0 || w < 100 || h < 100 ||
            x + w > width || y + h > height)
            throw std::runtime_error("invalid viewport for " + name);
        // Interior rectangles lie on the orange cube face and in open grid space.
        const int cubeTop = h * 35 / 100, cubeBottom = h * 47 / 100;
        const int cubeLeft = w * 42 / 100, cubeRight = w * 52 / 100;
        int covered = 0, coveredChanges = 0, open = 0, openChanges = 0;
        for (int row = cubeTop; row < cubeBottom; ++row) {
            for (int col = cubeLeft; col < cubeRight; ++col) {
                const auto i = (static_cast<std::size_t>(y + row) * width + x + col) * 4;
                if (off.get()[i] > off.get()[i + 2] + 20) ++covered;
                if (std::memcmp(off.get() + i, on.get() + i, 3) != 0) ++coveredChanges;
            }
        }
        for (int row = h * 52 / 100; row < h * 86 / 100; ++row) {
            for (int col = w * 15 / 100; col < w * 37 / 100; ++col) {
                const auto i = (static_cast<std::size_t>(y + row) * width + x + col) * 4;
                ++open;
                const auto maxDelta = (std::max)({
                    std::abs(off.get()[i] - on.get()[i]),
                    std::abs(off.get()[i + 1] - on.get()[i + 1]),
                    std::abs(off.get()[i + 2] - on.get()[i + 2])});
                if (maxDelta > 4) ++openChanges;
            }
        }
        const int expectedCovered = (cubeBottom - cubeTop) * (cubeRight - cubeLeft);
        if (covered != expectedCovered || coveredChanges != 0 || openChanges < open / 100)
            throw std::runtime_error(name + " grid pixels failed: cube=" + std::to_string(covered) + "/" +
                std::to_string(expectedCovered) + ", covered changes=" + std::to_string(coveredChanges) +
                ", open changes=" + std::to_string(openChanges));
        std::printf("[Editor grid] %s PASS open changes=%d/%d covered changes=0/%d\n",
            name.c_str(), openChanges, open, covered);
    }
}

static int RunEditorCompare(int argc, char** argv) {
    const bool resizeSmoke=std::string(argv[1])=="--editor-resize-smoke";
    std::string output,deviceName,capturePath; bool threaded=true, rtToggle=false, gridOcclusion=false, landscapeCapture=false, landscapeInputTest=false;
    int orthographic=0;
    for (int i=2;i<argc;++i) {
        const std::string arg(argv[i]);
        if (arg.rfind("--output-dir=",0)==0) output=arg.substr(13);
        else if (arg.rfind("--capture=",0)==0) capturePath=arg.substr(10);
        else if (arg.rfind("--vk-capture=",0)==0) capturePath=arg.substr(13);
        else if (arg.rfind("--device=",0)==0) deviceName=arg.substr(9);
        else if (arg=="--thread=0") threaded=false;
        else if (arg=="--thread=1") threaded=true;
        else if (arg=="--rt-toggle") rtToggle=true;
        else if (arg=="--grid-occlusion") gridOcclusion=true;
        else if (arg=="--landscape-capture") landscapeCapture=true;
        else if (arg=="--landscape-input-test") { landscapeCapture=true; landscapeInputTest=true; }
        else if (arg=="--ortho=top") orthographic=1;
        else if (arg=="--ortho=front") orthographic=2;
        else if (arg=="--ortho=side") orthographic=3;
        else { std::fprintf(stderr,"unknown editor comparison argument: %s\n",arg.c_str()); return 2; }
    }
    if(output.empty()) { std::fprintf(stderr,"editor comparison requires --output-dir\n"); return 2; }
    if(resizeSmoke && !threaded) { std::fprintf(stderr,"resize smoke requires render thread On\n"); return 2; }
    const auto root=std::filesystem::absolute(std::filesystem::u8path(output));
    if(capturePath.empty()) capturePath=(root/"editor.png").string();
    else capturePath=std::filesystem::absolute(std::filesystem::u8path(capturePath)).string();
    std::filesystem::create_directories(root/"work"/"Content");
    std::filesystem::create_directories(root/"work"/"Config");
    const auto oldPath=std::filesystem::current_path();
    struct Restore { std::filesystem::path path; int argc; char** argv; ~Restore(){std::filesystem::current_path(path); __argc=argc; __argv=argv;} } restore{oldPath,__argc,__argv};
    std::vector<char*> rawArgs(__argv,__argv+__argc); rawArgs.push_back(nullptr);
    __argc=static_cast<int>(rawArgs.size()-1); __argv=rawArgs.data();
    std::filesystem::current_path(root/"work");
    FRenderThreadTestEditor app;
    if(!app.Init(1280,800,"Editor comparison")) return 1;
    const bool requestedVulkan=RequestedVulkan(true);
    if(requestedVulkan && app.RHIBackend()!=ERHIBackend::Vulkan) {
        if(VulkanDeviceUnavailable(app)) {std::printf("SKIP: Vulkan backend unavailable\n"); return 0;}
        std::fprintf(stderr,"editor comparison: Vulkan initialization fell back to OpenGL\n"); return 1;
    }
    FConsoleManager::Get().FindConsoleVariable("r.RenderThread")->Set(threaded ? "1":"0");
    FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device","","Vulkan device")->Set(deviceName.c_str());
    FEngineLoop loop; bool started=false;
    try {
        if(loop.Init(app)!=0) throw std::runtime_error("editor initialization failed"); started=true;
        if (requestedVulkan && app.RHIBackend()!=ERHIBackend::Vulkan) {
            const bool unavailable=VulkanDeviceUnavailable(app);
            loop.Exit(); started=false;
            if (unavailable) { std::printf("SKIP: Vulkan backend unavailable after initialization\n"); return 0; }
            throw std::runtime_error("Vulkan editor fell back to OpenGL");
        }
        FEditorDeletionTestAccess::PrepareComparison(app);
        if (orthographic) FEditorDeletionTestAccess::SetComparisonProjection(app,orthographic);
        if(landscapeCapture) FEditorDeletionTestAccess::PrepareLandscapeCapture(app);
        for(int i=0;i<3;++i) loop.Tick();
        if (orthographic && !FEditorDeletionTestAccess::PickComparisonActor(app))
            throw std::runtime_error("orthographic viewport CPU picking missed the projected actor");
        if(landscapeInputTest) {
            ImGuiIO& io=ImGui::GetIO(); io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse; io.ConfigInputTrickleEventQueue=false;
            FEditorDeletionTestAccess::EnableInput(app);
            ImGui_ImplGlfw_CursorEnterCallback(app.Window(),1);
            const glm::vec2 corner=FEditorDeletionTestAccess::LandscapePoint(app,0);
            const auto move=[&](glm::vec2 pos) { ImGui_ImplGlfw_CursorPosCallback(app.Window(),pos.x,pos.y); };
            const auto button=[&](bool down) { io.AddMouseButtonEvent(0,down); };
            // Outside the radius, the gizmo axis receives the press.
            move(corner+glm::vec2(10.f,0)); loop.Tick(); button(true); loop.Tick();
            if(FEditorDeletionTestAccess::LandscapeDragging(app) || !ImGuizmo::IsUsing())
                throw std::runtime_error("outside marker radius did not select the gizmo");
            button(false); loop.Tick();
            // The corner lies at the gizmo origin. An in-radius press must start its point drag.
            move(corner+glm::vec2(8.9f,0)); loop.Tick(); button(true); loop.Tick();
            if(!FEditorDeletionTestAccess::LandscapeDragging(app)) throw std::runtime_error("corner marker lost to gizmo");
            move(corner+glm::vec2(8.9f,-10.f)); loop.Tick();
            const float expected=170.2938637f/FEditorDeletionTestAccess::ViewportHeight(app);
            if(std::abs(FEditorDeletionTestAccess::LandscapeCorner(app)-expected)>0.002f)
                throw std::runtime_error("viewport drag delta differs from independent camera projection");
            button(false); loop.Tick();
            std::printf("[Landscape viewport input] corner/gizmo/radius/drag PASS\n");
        }
        if(rtToggle) {
            if(!app.VulkanDevice()) throw std::runtime_error("RT toggle requires Vulkan");
            FEditorDeletionTestAccess::SetRayTracing(app,true);
            for(int i=0;i<5;++i) loop.Tick();
            FlushRenderingCommands();
            const auto enabled=app.RendererStats();
            FEditorDeletionTestAccess::SetRayTracing(app,false);
            for(int i=0;i<5;++i) loop.Tick();
            FlushRenderingCommands();
            const auto disabled=app.RendererStats();
            std::printf("[Editor RT toggle] on-dispatches=%llu off-dispatch-delta=%llu\n",
                (unsigned long long)enabled.rayDispatches,
                (unsigned long long)(disabled.rayDispatches-enabled.rayDispatches));
            if(enabled.activeRayBackend!=ERayBackendKind::Vulkan || !enabled.rayDispatches ||
                disabled.activeRayBackend!=ERayBackendKind::None || disabled.rayDispatches!=enabled.rayDispatches)
                throw std::runtime_error("editor RT on/off dispatch contract failed");
        }
        int panelChanges=0, previousWidth=-1;
        if(resizeSmoke) {
            if(!app.VulkanDevice()) throw std::runtime_error("resize smoke requires Vulkan");
            { int x,y,w,h; FEditorDeletionTestAccess::ComparisonRect(app,x,y,w,h); previousWidth=w; }
            for(int i=0;i<10;++i) {
                FEditorDeletionTestAccess::ResizeComparisonPanel(app,180.f+float(i%2)*140.f);
                loop.Tick(); loop.Tick(); FlushRenderingCommands();
                int x,y,w,h; FEditorDeletionTestAccess::ComparisonRect(app,x,y,w,h);
                if(previousWidth>=0 && w!=previousWidth) ++panelChanges;
                previousWidth=w;
            }
            int initialWidth=0, initialHeight=0, resizedWidth=0, resizedHeight=0;
            glfwGetFramebufferSize(app.Window(),&initialWidth,&initialHeight);
            glfwSetWindowSize(app.Window(),1000,700); loop.Tick(); loop.Tick();
            glfwGetFramebufferSize(app.Window(),&resizedWidth,&resizedHeight);
            glfwIconifyWindow(app.Window()); loop.Tick(); loop.Tick();
            const bool iconified=glfwGetWindowAttrib(app.Window(),GLFW_ICONIFIED)==GLFW_TRUE;
            const auto minimizedFrames=app.VulkanMinimizedFrameCount();
            glfwRestoreWindow(app.Window()); loop.Tick(); loop.Tick(); loop.Tick();
            const bool restored=glfwGetWindowAttrib(app.Window(),GLFW_ICONIFIED)==GLFW_FALSE;
            std::printf("[Editor resize] panel-changes=%d iconified=%d restored=%d\n",panelChanges,iconified,restored);
            std::printf("[Editor resize] framebuffer=%dx%d->%dx%d minimized-frames=%u\n",initialWidth,initialHeight,resizedWidth,resizedHeight,minimizedFrames);
            if(panelChanges!=10 || !iconified || !restored || resizedWidth<=0 || resizedHeight<=0 ||
                (initialWidth==resizedWidth && initialHeight==resizedHeight) || minimizedFrames==0)
                throw std::runtime_error("editor resize/minimize actions failed");
        }
        auto screenshot=app.RequestScreenshot(capturePath); loop.Tick(); std::string captureError;
        if(!app.FlushScreenshots(screenshot,captureError)) throw std::runtime_error("screenshot capture failed: "+captureError);
        FlushRenderingCommands();
        int width=0,height=0,x=0,y=0,w=0,h=0;
        glfwGetFramebufferSize(app.Window(),&width,&height);
        FEditorDeletionTestAccess::ComparisonRect(app,x,y,w,h);
        if(width<=0 || height<=0 || w<=0 || h<=0 || x<0 || y<0 || x+w>width || y+h>height)
            throw std::runtime_error("invalid editor viewport rectangle");
        std::vector<unsigned char> pixels;
        std::string error;
        int pw=0,ph=0,channels=0; auto* image=stbi_load(capturePath.c_str(),&pw,&ph,&channels,4);
        if(!image || pw!=width || ph!=height) { if(image) stbi_image_free(image); throw std::runtime_error("invalid screenshot capture"); }
        pixels.assign(image,image+static_cast<std::size_t>(width)*height*4); stbi_image_free(image);
        std::ofstream bin(root/"editor.bin",std::ios::binary); bin.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());
        std::ofstream meta(root/"viewport.txt"); meta<<width<<' '<<height<<' '<<x<<' '<<y<<' '<<w<<' '<<h<<'\n';
        if(!bin || !meta) throw std::runtime_error("editor comparison output failed");
        if (gridOcclusion) CheckEditorGrid(app, loop, root);
        if(resizeSmoke) {
            FEditorDeletionTestAccess::ReleaseComparisonTarget(app);
            FImGuiTextureStats textureStats;
            auto* device=app.VulkanDevice();
            SubmitRenderingCommand("DrainEditorDescriptors",[&] {
                auto* renderer=FImGuiVulkanRenderer::ActiveFor(*device);
                if(!renderer) return;
                for(int i=0;i<4;++i) {
                    if(device->BeginFrame()) { renderer->NewFrame(); const float black[4]={0,0,0,1}; device->ClearAndPresent(black); }
                }
                textureStats=renderer->TextureStats();
            }); FlushRenderingCommands();
            std::printf("[Editor resize] descriptors registered=%llu released=%llu live=%llu pending=%llu\n",
                (unsigned long long)textureStats.registered,(unsigned long long)textureStats.released,
                (unsigned long long)textureStats.live,(unsigned long long)textureStats.pending);
            if(textureStats.registered<11 || textureStats.registered!=textureStats.released || textureStats.live || textureStats.pending)
                throw std::runtime_error("editor descriptor lifetime mismatch");
        }
        loop.Exit(); started=false; const auto validation=app.VulkanValidationMessageCount();
        std::printf("[Editor comparison] %s validation=%u size=%dx%d viewport=%d,%d,%d,%d\n",validation ? "FAIL":"PASS",validation,width,height,x,y,w,h);
        return validation ? 1 : 0;
    } catch(const std::exception& e) {
        if(!started && requestedVulkan && VulkanDeviceUnavailable(app)) {std::printf("SKIP: %s\n",e.what()); try{loop.Exit();}catch(...){} return 0;}
        std::fprintf(stderr,"editor comparison failed: %s\n",e.what()); if(started) try{loop.Exit();}catch(...){} return 1;
    }
}

struct FInputStateTestAccess { static void PressMouse(FInputState& s) { s.buttons_[0]=s.mousePressed_[0]=true; } };
static int RunVulkanEditorPIEUISmoke(int argc, char** argv) {
    std::string capture;
    for(int i=2;i<argc;++i) { std::string arg=argv[i]; if(arg.rfind("--capture=",0)==0) capture=arg.substr(10); }
    if(capture.empty()) { std::fprintf(stderr,"PIE UI smoke requires --capture\n"); return 2; }
    FRenderThreadTestEditor editor;
    if(!editor.Init(1280,800,"PIE UI smoke")) return 1;
    FEngineLoop loop;
    try {
        if(loop.Init(editor)!=0) return 1;
        if(!editor.VulkanDevice()) { loop.Exit(); std::fprintf(stderr,"PIE UI smoke requires Vulkan\n"); return 1; }
        for(int i=0;i<4;++i) loop.Tick();
        FEditorDeletionTestAccess::StartDemoPIE(editor);
        for(int i=0;i<4;++i) loop.Tick();
        auto root=FEditorDeletionTestAccess::DemoRoot(editor);
        if(!root || root->Children().size()<5) throw std::runtime_error("demo HUD absent");
        auto button=std::dynamic_pointer_cast<UButton>(root->Children()[2]);
        if(!button) throw std::runtime_error("demo button absent");
        auto health=std::dynamic_pointer_cast<UProgressBar>(root->Children()[1]);
        if(!health) throw std::runtime_error("demo health bar absent");
        const float before=health->percent;
        int x,y,w,h; FEditorDeletionTestAccess::ComparisonRect(editor,x,y,w,h);
        if(x==0 && y==0) throw std::runtime_error("viewport not offset");
        const auto g=button->Geometry(); FInputSnapshot in; in.cursor={float(x)+g.pos.x+5,float(y)+g.pos.y+5}; in.down[0]=in.pressed[0]=true;
        FInputStateTestAccess::PressMouse(in.world); FEditorDeletionTestAccess::FilterWidget(editor,in);
        auto out=editor.WidgetApp().RouteInput(in); if(out.pressed[0] || out.world.MousePressed(0)) throw std::runtime_error("game received button press");
        in={}; in.cursor={float(x)+g.pos.x+5,float(y)+g.pos.y+5}; in.released[0]=true; FEditorDeletionTestAccess::FilterWidget(editor,in); editor.WidgetApp().RouteInput(in);
        if(std::abs(health->percent-(before-.1f))>.001f || editor.WidgetApp().FocusedWidget()!=button.get()) throw std::runtime_error("demo click/focus failed");
        FEditorDeletionTestAccess::FocusViewport(editor);
        in={}; in.keyDowns={{GLFW_KEY_TAB,0}}; FEditorDeletionTestAccess::FilterWidget(editor,in);
        out=editor.WidgetApp().RouteInput(in); if(!out.keyDowns.empty() || editor.WidgetApp().FocusedWidget()==button.get()) throw std::runtime_error("PIE Tab traversal failed");
        glfwSetWindowSize(editor.Window(),1600,900); for(int i=0;i<8;++i) loop.Tick();
        int rx,ry,rw,rh; FEditorDeletionTestAccess::ComparisonRect(editor,rx,ry,rw,rh);
        const auto hg=health->Geometry(); if(rw==w || std::abs(hg.pos.x+hg.size.x-(rw-30.f))>.01f) throw std::runtime_error("resized health margin failed");
        for(int i=0;i<3;++i) loop.Tick();
        if(!loop.CaptureFinalFrame(capture)) throw std::runtime_error("capture failed");
        FEditorDeletionTestAccess::Stop(editor);
        if(FEditorDeletionTestAccess::IsPlaying(editor) || editor.WidgetApp().HasRoots() || editor.WidgetApp().FocusedWidget()) throw std::runtime_error("editor input not restored");
        const auto validation=editor.VulkanValidationMessageCount(); loop.Exit();
        if(validation) throw std::runtime_error("Vulkan validation messages");
        std::printf("[PIE UI smoke] filtered click resize stop PASS validation=0\n"); return 0;
    } catch(const std::exception& e) { std::fprintf(stderr,"[PIE UI smoke] FAIL %s\n",e.what()); loop.Exit(); return 1; }
}

int main(int argc, char** argv)
{
    std::vector<char*> filtered;
    filtered.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i)
        if (i == 0 || std::string(argv[i]).rfind("--rhi=", 0) != 0) filtered.push_back(argv[i]);
    argc = static_cast<int>(filtered.size());
    filtered.push_back(nullptr);
    argv = filtered.data();
    std::vector<char*> ordinaryArgs;
    for(int i=0;i<argc;++i) {
        const std::string value(argv[i]);
        if(i==0 || (value.rfind("--capture=",0)!=0 && value.rfind("--vk-capture=",0)!=0 && value!="--vulkan-force-unavailable")) ordinaryArgs.push_back(argv[i]);
    }
    const std::string arg = ordinaryArgs.size()>1 ? ordinaryArgs[1] : "";
    const auto positionalCount=ordinaryArgs.size();
    // Keep capture options available to special-mode parsers, after the mode and positional arguments.
    for(int i=1;i<argc;++i) {
        const std::string value(argv[i]);
        if(value.rfind("--capture=",0)==0 || value.rfind("--vk-capture=",0)==0) ordinaryArgs.push_back(argv[i]);
    }
    const int modeArgc=static_cast<int>(ordinaryArgs.size());
    ordinaryArgs.push_back(nullptr);
    char** const modeArgv=ordinaryArgs.data();
    if (arg == "--vulkan-validation-selftest") return RunVulkanValidationSelfTest();
    if (arg == "--vulkan-sync-validation-probe") return RunVulkanSyncValidationProbe();
    if (arg == "--vulkan-rhi-selftest") return RunVulkanRHISelfTest();
    if (arg == "--rhi-cube-compare") return RunRHICubeCompare(modeArgc, modeArgv);
    if (arg == "--rhi-gbuffer-compare") return RunRHIGBufferCompare(modeArgc, modeArgv);
    if (arg == "--rhi-final-compare") return RunRHIFinalCompare(modeArgc, modeArgv);
    if (arg == "--ray-scene-capture") return RunRaySceneCapture(modeArgc, modeArgv);
    if (arg == "--vulkan-ray-counters") return RunVulkanRayCounters(modeArgc, modeArgv);
    if (arg == "--vulkan-smoke") return RunVulkanSmoke(modeArgc, modeArgv);
    if (arg == "--rhi-selection-selftest") return RunRHISelectionGates();
    struct FForcedGLArgs {
        int oldCount = __argc;
        char** oldArgs = __argv;
        char gl[9] = "--rhi=gl";
        std::vector<char*> args;
        void enable() {
            args.assign(oldArgs, oldArgs + oldCount);
            args.push_back(gl);
            args.push_back(nullptr);
            __argc = static_cast<int>(args.size()) - 1;
            __argv = args.data();
        }
        ~FForcedGLArgs() { __argc = oldCount; __argv = oldArgs; }
    } forcedArgs;
    if (arg == "--render-thread-selftest" || arg == "--render-thread-evidence" || arg == "--render-thread-default-evidence") forcedArgs.enable();
    if (arg == "--render-thread-selftest") return RunRenderThreadSelfTest();
    if (arg == "--vk-editor-pie-ui-smoke") return RunVulkanEditorPIEUISmoke(modeArgc,modeArgv);
    if (arg == "--editor-compare" || arg == "--editor-resize-smoke") return RunEditorCompare(modeArgc, modeArgv);
    if (arg == "--render-thread-evidence") return RunRenderThreadEvidence();
    if (arg == "--render-thread-default-evidence") return RunRenderThreadDefaultEvidence();
    if (arg == "--hw6" || arg == "--demo" || arg == "--render-performance-selftest" || arg == "--ray-compute-init-selftest" ||
        arg == "--deprecated-raytracer-lifecycle-selftest" || arg == "--raster-lighting-baseline" ||
        arg.rfind("--hw-raster-selftest=", 0) == 0 || arg.rfind("--raster-lighting-selftest=", 0) == 0 ||
        arg.rfind("--ray-effects-selftest=", 0) == 0) {
        FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set("0");
        forcedArgs.enable();
        std::printf("[Test] legacy GL gate render thread Off; OpenGL forced\n");
    }
    if (arg == "--render-performance-selftest") return RunRenderPerformanceGates();
    if (arg == "--ray-compute-init-selftest") return RunComputeInitGate();
    if (arg == "--deprecated-raytracer-lifecycle-selftest")
        return RunDeprecatedRayTracerLifecycleGates();

    const std::string hardwareRasterPrefix = "--hw-raster-selftest=";
    if (arg.rfind(hardwareRasterPrefix, 0) == 0)
    {
        const std::string outputPath = arg.substr(hardwareRasterPrefix.size());
        if (outputPath.empty())
        {
            std::fprintf(stderr, "--hw-raster-selftest requires an output .ppm path\n");
            return 2;
        }
        return RunHardwareRasterGates(outputPath);
    }

    if (arg == "--raster-lighting-baseline")
        return RunRasterLightingLegacyBaseline();

    const std::string rasterLightingPrefix = "--raster-lighting-selftest=";
    if (arg.rfind(rasterLightingPrefix, 0) == 0)
    {
        const std::string outputPath = arg.substr(rasterLightingPrefix.size());
        if (outputPath.empty())
        {
            std::fprintf(stderr, "--raster-lighting-selftest requires an output .ppm path\n");
            return 2;
        }
        return RunRasterLightingGates(outputPath);
    }

    const std::string rayEffectsPrefix = "--ray-effects-selftest=";
    if (arg.rfind(rayEffectsPrefix, 0) == 0)
    {
        const std::string outputPath = arg.substr(rayEffectsPrefix.size());
        if (outputPath.empty())
        {
            std::fprintf(stderr, "--ray-effects-selftest requires an output .ppm path\n");
            return 2;
        }
        return RunRayEffectsGates(outputPath);
    }

    if (arg == "--fbxtest")
        return RunFbxGates();

    if (arg == "--meshrevisiontest")
        return RunMeshRevisionGates();

    if (arg == "--hw6")          // HW6 Q1-Q3 visual: keys 1=Flat 2=Gouraud 3=Phong
    {
        HW6Demo app;
        if (!app.Init(1024, 1024, "HW6:  1=Flat  2=Gouraud  3=Phong")) return -1;
        return GuardedMain(app, argc, argv);
    }

    if (arg == "--demo")          // mesh-mode demo (keys 1-6)
    {
        MeshDemo app;
        if (!app.Init(1024, 1024, "Mesh: 1=raster 2=RT 3=depth 4=hybrid 5=OBJ 6=FBX")) return -1;
        return GuardedMain(app, argc, argv);
    }

    if (arg == "--game")          // standalone GAME runtime: --game <world.path>
    {
        const std::string worldPath = (positionalCount > 2 && std::string(modeArgv[2]).rfind("--",0)!=0) ? modeArgv[2] : "Content/EditorWorld.world";
        if (modeArgc > 3 && std::any_of(modeArgv+3,modeArgv+modeArgc,[](const char* value) { return std::string(value)=="--vk-game-smoke" || std::string(value)=="--vk-game-ui-smoke"; }))
            return RunVulkanGameSmoke(worldPath,modeArgc,modeArgv);
        GameEngine game(worldPath);
        game.SetDemoHUD(std::any_of(argv+1, argv+argc, [](const char* v) { return std::string(v)=="--demo-hud"; }));
        if (!game.Init(1280, 800, "Game")) return -1;
        return GuardedMain(game, argc, argv);
    }

    // default: the ImGui editor (page 7)
    EditorEngine editor;
    editor.SetSingleExecutableGame(true);
    if (!editor.Init(1280, 800, "MyEngine Editor")) return -1;
    return GuardedMain(editor, argc, argv);
}
