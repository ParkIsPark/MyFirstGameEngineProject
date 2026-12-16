#include <tuple>
// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name ScriptEditorWorkflowTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// ScriptEditorWorkflowTest.cpp -- focused GL-free Task 7 coverage.
//
// MSYS2 UCRT64 filesystem-focused build/run (the macro selects the assertions
// whose exact production unit is FEditorAssetWorkflow.cpp):
//   C:\msys64\ucrt64\bin\g++.exe -std=c++17 -Wall -Wextra -DTASK7_UCRT_FILESYSTEM_ONLY -Iinclude -IEngine\Editor -IEngine\Serialization -IEngine\World -IEngine\Script -IEngine\Core -IEngine\Light -IEngine\Mesh -IEngine\Physics -IEngine\RayTracing Test\ScriptEditorWorkflowTest.cpp Engine\Editor\FEditorAssetWorkflow.cpp -o script_editor_filesystem_ucrt64_test.exe; if ($LASTEXITCODE -eq 0) { .\script_editor_filesystem_ucrt64_test.exe }
//
// Build/run from the repository root after building Engine.sln Debug|Win32:
//   $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x86 >nul && cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG /Fo:bin\ScriptEditorWorkflowTest.obj /Iinclude /IEngine\Editor /IEngine\Serialization /IEngine\World /IEngine\Script /IEngine\Core /IEngine\Light /IEngine\Mesh /IEngine\Physics /IEngine\Import /IEngine\RayTracing /IEngine\Acceleration Test\ScriptEditorWorkflowTest.cpp /Fe:script_editor_workflow_test.exe bin\Engine.lib /link /OPT:NOREF,NOICF /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib'; & cmd.exe /d /c $cmd
//   $env:Path = "$PWD\bin;$env:Path"; .\script_editor_workflow_test.exe

#include "FEditorAssetWorkflow.h"
#ifndef TASK7_UCRT_FILESYSTEM_ONLY
#include "EditorEngine.h"
#include "FArchive.h"
#include "FProjectDescriptor.h"
#include "FFileDialog.h"
#include "UI/FEditorPanels.h"
#endif
#include "FWorldSerializer.h"
#include "UWorld.h"
#include "UScene.h"
#include "AActor.h"
#include "UScriptComponent.h"
#include "UMeshComponent.h"
#include "UMesh.h"
#include "UObjImporter.h"
#include "UBoxComponent.h"
#include "UScriptSubsystem.h"
#include "UScriptWorldSubsystem.h"

#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    int failures = 0;

    void Check(bool value, const char* name)
    {
        std::cout << (value ? "PASS " : "FAIL ") << name << '\n';
        if (!value) ++failures;
    }

    void Write(const fs::path& path, const std::string& text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    std::string Read(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }

    std::vector<std::string> AssetPaths(const std::vector<FEditorContentAsset>& assets)
    {
        std::vector<std::string> result;
        for (const auto& asset : assets)
            result.push_back(asset.relativePath.generic_string() + ":" + asset.category);
        return result;
    }

#ifndef TASK7_UCRT_FILESYSTEM_ONLY
    size_t Count(const std::string& text, const std::string& needle)
    {
        size_t count = 0;
        for (size_t pos = 0; (pos = text.find(needle, pos)) != std::string::npos; pos += needle.size())
            ++count;
        return count;
    }
#endif

    bool MakeDirectoryLink(const fs::path& link, const fs::path& target)
    {
        std::error_code ec;
        fs::create_directory_symlink(target, link, ec);
#ifdef _WIN32
        if (ec)
        {
            const std::wstring command = L"cmd.exe /d /c mklink /J \"" + link.wstring() +
                L"\" \"" + target.wstring() + L"\" >nul";
            return _wsystem(command.c_str()) == 0;
        }
#endif
        return !ec;
    }

    bool MakeFileLink(const fs::path& link, const fs::path& target)
    {
        std::error_code ec;
        fs::create_symlink(target, link, ec);
#ifdef _WIN32
        if (ec)
        {
            const std::wstring command = L"cmd.exe /d /c mklink \"" + link.wstring() +
                L"\" \"" + target.wstring() + L"\" >nul 2>nul";
            return _wsystem(command.c_str()) == 0;
        }
#endif
        return !ec;
    }

    struct TrackedComponent final : UActorComponent
    {
        explicit TrackedComponent(int& destructions) : destructions_(&destructions) {}
        ~TrackedComponent() override { ++*destructions_; }
        std::string_view TypeName() const override { return "Tracked"; }
        int* destructions_;
    };
}

int main()
{
#ifndef TASK7_UCRT_FILESYSTEM_ONLY
    { const wchar_t valid[]=L"C:\\Content\\asset.obj"; const wchar_t malformed[]={L'a',L'b'};
      Check(FFileDialog::ParseSingleSelection(valid,std::size(valid))==fs::path(valid) &&
            FFileDialog::ParseSingleSelection(malformed,std::size(malformed)).empty() &&
            FFileDialog::ParseSingleSelection(nullptr,0).empty(), "native dialog single-selection buffer is bounded"); }
#endif

#ifndef TASK7_UCRT_FILESYSTEM_ONLY
    {
        UWorld world;
    world.GetScene().renderOverrides.rayTracing = true;
    const auto flat = ResolveRenderFeatures(FRenderFeatures{},2,0,world.GetScene().renderOverrides);
    Check(!flat.features.rayTracing && world.GetScene().renderOverrides.rayTracing == true, "Flat request disables RT without changing saved setting");
    const auto phong = ResolveRenderFeatures(FRenderFeatures{},2,2,world.GetScene().renderOverrides);
    Check(phong.features.rayTracing && world.GetScene().renderOverrides.rayTracing == true, "Phong request preserves saved RT setting");
    }
#endif

    const fs::path root = fs::temp_directory_path() / ("Lua editor workflow " + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    if (const char* project=std::getenv("EDITOR_CPP_CLASS_TEST_PROJECT")) {
        fs::path header; std::string error;
        Check(CreateEditorCppClass(fs::path(project),"GeneratedActor",false,header,error), "generate Actor in build fixture");
        Check(CreateEditorCppClass(fs::path(project),"GeneratedComponent",true,header,error), "generate Component in build fixture");
    }
    {
        const fs::path project=root / "CppProject";
        Write(project / "Source/GameModule.cpp", "\xef\xbb\xbf#include \"FModuleRegistrar.h\"\nclass Module { void Startup(FModuleRegistrar& registrar) override { } };\n");
        Write(project / "EngineRoot.props", "<EngineRootDir>../LinkedEngine</EngineRootDir>");
        Check(ResolveEditorEngineRoot(project)==(root/"LinkedEngine").lexically_normal(), "resolve documentation against linked engine root");
        fs::remove(project / "EngineRoot.props");
        fs::path header; std::string error;
        Check(!CreateEditorCppClass(project,"World",true,header,error) && !fs::exists(project / "Source/World.h"), "reject engine UWorld collision before creating files");
        Check(!CreateEditorCppClass(project,"ActorComponent",true,header,error) && !fs::exists(project / "Source/ActorComponent.h"), "reject component parent collision before creating files");
        Write(project / "Source/Nested/Existing.h", "class [[nodiscard]] AScoreSubsystem {};\nusing UExistingAlias = int;\n");
        Check(!CreateEditorCppClass(project,"ScoreSubsystem",false,header,error) && !fs::exists(project / "Source/ScoreSubsystem.h"), "reject nested project C++ type collision");
        Check(!CreateEditorCppClass(project,"ExistingAlias",true,header,error) && !fs::exists(project / "Source/ExistingAlias.h"), "reject project type alias collision");
        Check(CreateEditorCppClass(project,"Mover",false,header,error) && fs::exists(header) &&
              Read(project / "Source/GeneratedRegistration.cpp").find("RegisterGeneratedMover(registrar)")!=std::string::npos &&
              Read(project / "Source/GameModule.cpp").find("RegisterGeneratedClasses(registrar)")!=std::string::npos,
              "generate Actor and install its registration hook");
        Check(Read(project / "Source/GameModule.cpp").compare(0,3,"\xef\xbb\xbf")==0, "preserve UTF-8 BOM when migrating Startup hook");
        const auto original=Read(header);
        Check(!CreateEditorCppClass(project,"Mover",false,header,error) && Read(project / "Source/Mover.h")==original,
              "class generation never overwrites existing source");
        Check(CreateEditorCppClass(project,"Health",true,header,error) &&
              Read(project / "Source/Health.cpp").find("RegisterComponent<UHealth>")!=std::string::npos,
              "generate Component registration");
        Check(!CreateEditorCppClass(project,"../Escape",false,header,error), "class generation rejects path traversal");
    }
    {
        const fs::path content = root / "StartupProject" / "Content";
        Write(content / "Maps/Start.world", "world");
        Write(content / "Maps/Test #2.world", "world");
        std::string error;
        Check(ValidateEditorStartupWorld(content, "Maps/Start", error), "existing startup world accepted");
        Check(!ValidateEditorStartupWorld(content, "Maps/Start.world", error), "startup world extension rejected");
        Check(!ValidateEditorStartupWorld(content, "Maps/Missing", error), "missing startup world rejected");
        Check(!ValidateEditorStartupWorld(content, "../Outside", error), "outside startup world rejected");
        Check(!ValidateEditorStartupWorld(content, "Maps/Test #2", error) && error.find('#') != std::string::npos,
              "an existing world with a hash gets a startup field error");
        const fs::path ini=root / "StartupProject/DefaultEngine.ini";
        Write(ini,"[Startup]\nDefaultWorld=Old\n[Render]\nRayTracingBackend=Keep\nCustom=Value\n");
        Check(SaveEditorStartupWorldOnly(ini,"New",error) && Read(ini).find("DefaultWorld= New")!=std::string::npos &&
              Read(ini).find("RayTracingBackend=Keep")!=std::string::npos && Read(ini).find("Custom=Value")!=std::string::npos,
              "startup remap preserves unrelated render settings");
#ifndef TASK7_UCRT_FILESYSTEM_ONLY
        const std::string path = ini.string();
        FProjectDescriptor settings;
        const std::string before = Read(ini);
        Check(!FProjectDescriptor::SaveProjectSettings(path.c_str(), "Maps/Test #2", {}) &&
              !SaveEditorStartupWorldOnly(ini, "Maps/Test #2", error) && Read(ini) == before &&
              settings.LoadSettings(path.c_str()) && settings.startupWorld == "New",
              "both settings writers reject an INI delimiter and preserve the readable value");
        Check(FProjectDescriptor::SaveProjectSettings(path.c_str(), "Maps/Test 2", {}) &&
              settings.LoadSettings(path.c_str()) && settings.startupWorld == "Maps/Test 2",
              "startup names with inner spaces round-trip through Project Settings");
#endif
    }
#ifndef TASK7_UCRT_FILESYSTEM_ONLY
    {
        const fs::path content = root / "CreateProject" / "Content";
        fs::create_directories(content / "Scripts" / "Nested");
        fs::create_directories(content / "Other");
        fs::path created; std::string error;
        Check(CreateEditorLuaScript(content, "Scripts/Nested", "Actor", false, created, error) &&
              created.filename() == "Actor.lua" && Read(created).find("BeginPlay") != std::string::npos,
              "create actor Lua template in scripts folder");
        Check(!CreateEditorLuaScript(content, "Scripts/Nested", "Actor.lua", false, created, error) &&
              Read(content / "Scripts/Nested/Actor.lua").find("BeginPlay") != std::string::npos,
              "create Lua never overwrites existing file");
        Check(!CreateEditorLuaScript(content, "Other", "Bad.lua", false, created, error) &&
              !CreateEditorLuaScript(content, "Scripts", "../Bad.lua", false, created, error),
              "create Lua rejects outside folder and path traversal");
        Check(CreateEditorLuaScript(content, "Scripts", "Service.lua", true, created, error) &&
              Read(created).find("Initialize") != std::string::npos,
              "create subsystem Lua template");
    }
#endif
    {
        int launches = 0; std::string status;
        SetEditorShellLauncherForTest([&](const fs::path&, const std::wstring&) { ++launches; return true; });
        Check(!OpenWithShell(root / "missing.lua", status) && !status.empty() && launches == 0, "missing script does not launch shell");
        Check(!OpenInVisualStudio(root / "missing.sln", nullptr, status) && !status.empty() && launches == 0, "missing solution does not launch shell");
        Write(root / "open.lua", "-- test");
        Check(OpenWithShell(root / "open.lua", status) && launches == 1 && status.empty(), "script uses injected shell launcher");
        SetEditorShellLauncherForTest([](const fs::path&, const std::wstring&) { return false; });
        Check(!OpenWithShell(root / "open.lua", status) && !status.empty(), "shell failure returns a status");
        SetEditorShellLauncherForTest({});
        std::vector<std::wstring> verbs;
        SetEditorShellVerbLauncherForTest([&](const fs::path&, const std::wstring&, const wchar_t* verb) { verbs.emplace_back(verb); return verbs.size()==2; });
        Check(EditScriptWithShell(root / "open.lua", status) && verbs==std::vector<std::wstring>{L"edit",L"openas"}, "script editing falls back from edit to openas without open");
        std::vector<std::tuple<fs::path, std::wstring, std::wstring>> attempts;
        SetEditorShellVerbLauncherForTest([&](const fs::path& target, const std::wstring& args, const wchar_t* verb) {
            attempts.emplace_back(target, args, verb); return target == fs::path(L"notepad.exe");
        });
        Check(EditScriptWithShell(root / "open.lua", status) && attempts.size() == 3 &&
              std::get<2>(attempts[0]) == L"edit" && std::get<2>(attempts[1]) == L"openas" &&
              std::get<0>(attempts[2]) == fs::path(L"notepad.exe") &&
              std::get<1>(attempts[2]) == L"\"" + (root / "open.lua").wstring() + L"\"",
              "script editing falls back to Notepad without executing Lua");
        SetEditorShellVerbLauncherForTest({});
#ifdef _WIN32
        const fs::path korean = root / fs::path(L"\ud55c\uae00");
        Write(korean / "project.sln", "solution");
        const fs::path fakeVisualStudio = root / "fake-devenv.exe";
        Write(fakeVisualStudio, "not an executable");
        SetVisualStudioDiscoveryForTest(fakeVisualStudio, true);
        int solutionLaunches=0; std::vector<fs::path> requestedFiles; fs::path requestedSolution;
        SetVisualStudioOpenForTest([&](const fs::path& exe, const fs::path& sln, const std::vector<fs::path>& files) {
            ++solutionLaunches; requestedSolution=sln; requestedFiles=files; return exe == fakeVisualStudio;
        });
        const fs::path missingSource=korean / "missing.cpp";
        Check(OpenInVisualStudio(korean / "project.sln", &missingSource, status) && solutionLaunches==1 && requestedFiles.empty() && status.find("Source file not found")!=std::string::npos,
              "Korean solution opens despite stale source path");
        Write(korean / "source with space.cpp", "source"); Write(korean / "source with space.h", "header");
        const fs::path source=korean / "source with space.cpp";
        const bool openedProject=OpenInVisualStudio(korean / "project.sln", &source, status);
        Check(openedProject && requestedSolution == fs::absolute(korean / "project.sln") &&
              requestedFiles == std::vector<fs::path>{source, korean / "source with space.h"},
              "solution automation receives both unquoted source paths containing spaces");
        SetVisualStudioOpenForTest({});
        SetVisualStudioDiscoveryForTest({}, false);
#endif
    }
#ifndef TASK7_UCRT_FILESYSTEM_ONLY
    {
        const auto previous=fs::current_path(); const auto settingsRoot=root/"viewport-settings";
        fs::create_directories(settingsRoot/"Config"); fs::current_path(settingsRoot);
        Write("Config/EditorSettings.ini", "[Editor]\nSSAA = 2\n[Viewport]\nShadingModel = 0\n[Other]\nKeep = yes\n");
        const auto before=Read("Config/EditorSettings.ini");
        for(int i=0;i<40;++i) SetEditorViewportShading(i%3);
        const auto after=Read("Config/EditorSettings.ini");
        Check(std::count(before.begin(),before.end(),'\n')==std::count(after.begin(),after.end(),'\n') &&
              after.find("SSAA = 2")!=std::string::npos && after.find("Keep = yes")!=std::string::npos,
              "viewport shading updates existing key without growing or losing other settings");
        LoadEditorViewportShading(); Check(EditorViewportShading()==0, "viewport shading reloads last selection");
        SetEditorViewportShading(3);
        LoadEditorViewportShading(); Check(EditorViewportShading()==3, "PBR viewport shading round-trip");
        fs::remove("Config/EditorSettings.ini"); LoadEditorViewportShading();
        Check(EditorViewportShading()==2, "missing viewport settings resets to Phong");
        fs::current_path(previous);
    }
#endif
    const fs::path content = root / "Content";
    Write(content / "Root.world", "world");
    Write(content / "Meshes" / "Nested.obj", "mesh");
    Write(content / "Scripts" / "Top.lua", "top");
    Write(content / "Scripts" / "Nested" / "Deep.LUA", "deep");
    Write(content / "Scripts" / "Nested" / "Ignore.txt", "ignore");
    const fs::path externalPayload = root / "External Files" / "Payload.txt";
    Write(externalPayload, "external payload");
    const bool madeFileEscape = MakeFileLink(content / "Scripts" / "Linked.lua", externalPayload);
    const fs::path externalTree = root / "External Tree";
    Write(externalTree / "Escaped.lua", "must stay external");
    const bool madeDiscoveryJunction = MakeDirectoryLink(content / "Scripts" / "LinkedOutside", externalTree);

    // Mutation caught: replacing recursive traversal with a root-only scan, flattening
    // relative paths, or failing to classify Lua case-insensitively.
    const auto assets = DiscoverEditorContent(content);
    const auto paths = AssetPaths(assets);
    Check(paths == std::vector<std::string>{
            "Meshes/Nested.obj:Mesh",
            "Root.world:World",
            "Scripts/Nested/Deep.LUA:Script",
            "Scripts/Nested/Ignore.txt:Other",
            "Scripts/Top.lua:Script" },
        "content discovery is recursive, deterministic, and preserves nested script paths");
    const auto nested = std::find_if(assets.begin(), assets.end(), [](const auto& asset) {
        return asset.relativePath.generic_string() == "Scripts/Nested/Deep.LUA";
    });
    Check(nested != assets.end() && ResolveEditorContentPath(content, *nested) == content / "Scripts/Nested/Deep.LUA",
        "content entries reconstruct the original full nested path");
    FEditorContentAsset forgedEscape{ fs::path("../External Files/Payload.txt"), "Script", "[Lua]" };
    FEditorContentAsset linkedEscape{ fs::path("Scripts/LinkedOutside/Escaped.lua"), "Script", "[Lua]" };
    Check(madeDiscoveryJunction &&
          std::none_of(assets.begin(), assets.end(), [](const auto& asset) {
              return asset.relativePath.generic_string().find("Payload.txt") != std::string::npos ||
                     asset.relativePath.generic_string().find("LinkedOutside") != std::string::npos;
          }) &&
          ResolveEditorContentPath(content, forgedEscape).empty() &&
          ResolveEditorContentPath(content, linkedEscape).empty() &&
          (!madeFileEscape || ResolveEditorContentPath(content,
              FEditorContentAsset{ fs::path("Scripts/Linked.lua"), "Script", "[Lua]" }).empty()) &&
          fs::exists(externalPayload),
        "content discovery and resolution reject lexical escapes and external reparses");

    std::string mutationError;
    Check(!RenameEditorContentAsset(content, linkedEscape, "Renamed.lua", mutationError) &&
          !DeleteEditorContentAsset(content, linkedEscape, mutationError) &&
          fs::exists(externalTree / "Escaped.lua"),
        "rename and delete reject content identities crossing an external reparse");
    Write(content / "Scripts" / "Mutable" / "Rename.lua", "rename me");
    Write(content / "Scripts" / "Mutable" / "Delete.lua", "delete me");
    FEditorContentAsset renameAsset{ fs::path("Scripts/Mutable/Rename.lua"), "Script", "[Lua]" };
    FEditorContentAsset deleteAsset{ fs::path("Scripts/Mutable/Delete.lua"), "Script", "[Lua]" };
    Check(RenameEditorContentAsset(content, renameAsset, "Renamed.lua", mutationError) &&
          DeleteEditorContentAsset(content, deleteAsset, mutationError) &&
          fs::exists(content / "Scripts/Mutable/Renamed.lua") &&
          !fs::exists(content / "Scripts/Mutable/Delete.lua"),
        "rename and delete preserve safe nested content identity");
    Write(content / "RootRename.lua", "root rename");
    FEditorContentAsset rootRenameAsset{ fs::path("RootRename.lua"), "Script", "[Lua]" };
    Check(RenameEditorContentAsset(content, rootRenameAsset, "RootRenamed.lua", mutationError) &&
          fs::exists(content / "RootRenamed.lua"),
        "rename preserves existing root-level content behavior");

    fs::path created;
    Check(CreateEditorContentFolder(content, "", "", created, mutationError) && created == "NewFolder" &&
          CreateEditorContentFolder(content, "", "", created, mutationError) && created == "NewFolder1",
        "new folders receive unique default names");
    Check(CreateEditorContentFolder(content, "", "A", created, mutationError) &&
          CreateEditorContentFolder(content, "A", "B", created, mutationError) &&
          !MoveEditorContentEntry(content, "A", "A/B", created, mutationError) && fs::is_directory(content / "A/B"),
        "moving a folder into its descendant is rejected");
    Write(content / "A/x.lua", "x"); Write(content / "y.lua", "y");
    Check(MoveEditorContentEntry(content, "y.lua", "A", created, mutationError) && created == fs::path("A/y.lua") &&
          fs::exists(content / "A/y.lua"), "move relocates a file into a folder");
    Write(content / "x.lua", "collision");
    Check(!MoveEditorContentEntry(content, "x.lua", "A", created, mutationError) && fs::exists(content / "x.lua"),
        "move rejects existing names without overwriting");
    Check(RenameEditorContentEntry(content, "A/B", "C", mutationError) && fs::is_directory(content / "A/C") &&
          !RenameEditorContentEntry(content, "A", "..", mutationError) &&
          ResolveEditorContentEntryForShell(content, "").empty() &&
          ResolveEditorContentEntryForShell(content, "../outside").empty(),
        "folder rename and shell resolution enforce Content boundaries");

    Write(content / "RootCollision.png", "root body");
    Write(content / "Textures" / "RootCollision.png", "nested body");
    bool copiedAsset = true;
    std::string copyError;
    const fs::path retainedNested = CopyEditorAssetToContent(
        content / "Textures/RootCollision.png", content, copiedAsset, copyError);
    Check(retainedNested == fs::absolute(content / "Textures/RootCollision.png").lexically_normal() &&
          !copiedAsset && copyError.empty() &&
          Read(content / "RootCollision.png") == "root body" &&
          Read(content / "Textures/RootCollision.png") == "nested body",
        "copy-to-content preserves an existing nested asset without flattening or overwrite");
    Check(EditorWorldNameFromPath(content, content / "Root.world") == fs::path("Root") &&
          EditorWorldNameFromPath(content, content / "Worlds/Nested.world") == fs::path("Worlds/Nested"),
        "root and nested world names preserve their content-relative save locations");
    Check(EditorWorldIsContentAsset(content, content / "Root.world") &&
          !EditorWorldIsContentAsset(content, root / "Root.world"),
          "only in-Content worlds retain their save path");
    std::string remapped = "Content/Scripts/Old/Actor.lua";
    Check(RemapEditorContentReference(content, "Scripts/Old", "Scripts/New", remapped) &&
          remapped == "Content/Scripts/New/Actor.lua", "remap nested project-relative asset references");
    remapped = "Content/Scripts/Older/Actor.lua";
    Check(!RemapEditorContentReference(content, "Scripts/Old", "Scripts/New", remapped),
          "remap respects complete path components");
    Write(content / "CopySource/model.obj", "mtllib model.mtl\nv 0 0 0\n");
    Write(content / "CopySource/model.mtl", "newmtl sample\nmap_Kd texture.png\n");
    Write(content / "CopySource/texture.png", "image");
    fs::create_directories(content / "CopyDestination");
    fs::path copiedEntry; std::string copyEntryError;
    Check(CopyEditorContentEntry(content, "CopySource/model.obj", "CopySource", copiedEntry, copyEntryError) &&
          copiedEntry == fs::path("CopySource/model_1.obj"), "copy in same folder picks an unused name");
    Check(CopyEditorContentEntry(content, "CopySource/model.obj", "CopyDestination", copiedEntry, copyEntryError) &&
          fs::exists(content / "CopyDestination/model.mtl") && fs::exists(content / "CopyDestination/texture.png"),
          "copy OBJ carries material and texture sidecars");
    Write(root / "External/model.obj", "mtllib model.mtl\nv 0 0 0\n");
    Write(root / "External/model.mtl", "newmtl sample\nmap_Kd texture.png\n");
    Write(root / "External/texture.png", "image");
    fs::create_directories(content / "Imported");
    Check(ImportEditorContentFile(content, root / "External/model.obj", "Imported", copiedEntry, copyEntryError) &&
          fs::exists(content / "Imported/model.obj") && fs::exists(content / "Imported/model.mtl") &&
          fs::exists(content / "Imported/texture.png"), "import external OBJ and sidecars into selected folder");
    const std::string originalLibrary = "newmtl sample\r\nmap_Kd \"texture space.png\"\r\n";
    Write(root / "External/reuse.obj", "mtllib reuse.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n");
    Write(root / "External/reuse.mtl", originalLibrary);
    Write(root / "External/texture space.png", "spaced image");
    Write(content / "Reuse/reuse.mtl", originalLibrary);
    Check(ImportEditorContentFile(content, root / "External/reuse.obj", "Reuse", copiedEntry, copyEntryError) &&
          Read(content / "Reuse/reuse.mtl") == originalLibrary &&
          Read(content / "Reuse/texture space.png") == "spaced image",
          "reuse a byte-identical CRLF material library with a quoted texture");
    {
        const auto path = (content / "Reuse/reuse.obj").string();
        auto* resolved = UMesh::Resolve(path);
        Check(resolved && !resolved->materials.empty() &&
              fs::path(resolved->materials[0].diffuseTexPath) == content / "Reuse/texture space.png",
              "the reused library resolves its copied texture");
        UMesh::InvalidateResolved(path);
    }
    {
        const auto destination = content / "ReuseConflict";
        const std::string library = "newmtl sample\r\nmap_Kd -s 1 1 1 nested/texture.png\r\n";
        Write(root / "External/reuse-conflict.obj", "mtllib reuse-conflict.mtl\nv 0 0 0\n");
        Write(root / "External/reuse-conflict.mtl", library);
        Write(root / "External/nested/texture.png", "source texture");
        Write(destination / "reuse-conflict.mtl", library);
        // The full option-prefixed spelling only names a file in the destination.
        const auto shadowingTexture = destination / "-s 1 1 1 nested/texture.png";
        Write(shadowingTexture, "destination texture");
        Check(!ImportEditorContentFile(content, root / "External/reuse-conflict.obj", "ReuseConflict",
                                       copiedEntry, copyEntryError) &&
              copyEntryError.find("resolves a different texture") != std::string::npos && copiedEntry.empty(),
              "reject an unchanged material library when its map resolves to another file");
        Check(Read(destination / "reuse-conflict.mtl") == library && Read(shadowingTexture) == "destination texture" &&
              !fs::exists(destination / "nested") && !fs::exists(destination / "reuse-conflict.obj"),
              "roll back the copied texture and preserve existing sidecars after a map resolution conflict");
    }
    Write(root / "External/space.obj", "mtllib \"space model.mtl\" missing.mtl ../outside.mtl C:/outside.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n");
    Write(root / "External/space model.mtl", "newmtl sample\nKd 0.2 0.3 0.4\nmap_Kd \"texture space.png\"\nmap_Bump missing.png\n");
    Write(root / "External/texture space.png", "spaced image");
    Write(root / "outside.mtl", "newmtl sample\nKd 1 0 0\n");
    {
        const auto path = (root / "External/space.obj").string();
        auto meshes = UObjImporter::LoadMulti(path.c_str());
        Check(!meshes.empty() && meshes[0]->material.baseColor.r > .9f,
            "existing OBJ accepts parent-relative material references");
        for (auto* mesh : meshes) delete mesh;
    }
    fs::create_directories(content / "ImportedSpaced");
    Check(ImportEditorContentFile(content, root / "External/space.obj", "ImportedSpaced", copiedEntry, copyEntryError) &&
          fs::exists(content / "ImportedSpaced/space model.mtl") && fs::exists(content / "ImportedSpaced/texture space.png") &&
          copyEntryError.find("skipped") != std::string::npos, "import reports missing and unsafe sidecars while copying names with spaces");
    Write(content/"outside.mtl", "newmtl sample\nKd 1 0 0\n");
    {
        const auto path = (content / "ImportedSpaced/space.obj").string();
        auto* resolved = UMesh::Resolve(path);
        Check(resolved && resolved->triangleCount() == 1 && !resolved->materials.empty() &&
            resolved->materials[0].baseColor.r < .5f &&
            fs::path(resolved->materials[0].diffuseTexPath) == content / "ImportedSpaced/texture space.png",
            "imported OBJ resolves its validated material and texture with spaced names");
        UMesh::InvalidateResolved(path);
    }
    {
        const fs::path folder=root/"LegacyObj";
        const fs::path cpMtl=folder/fs::path(L"\ud55c\uae00.mtl"), cpTexture=folder/fs::path(L"\ud55c\uae00.ppm");
        const fs::path absoluteTexture=root/fs::path(L"\uc808\ub300 texture.ppm");
        const std::string ppm=std::string("P6\n1 1\n255\n")+std::string("\x42\x84\xC6",3);
        Write(absoluteTexture,ppm); Write(cpTexture,ppm);
        Write(cpMtl,"newmtl absolute\nKd 0.2 0.3 0.4\nmap_Kd \""+absoluteTexture.u8string()+"\"\nnewmtl korean\nKd 0.7 0.6 0.5\nmap_Kd "+cpTexture.filename().string()+"\n");
        const fs::path obj=folder/"legacy.obj";
        Write(obj,"mtllib \""+cpMtl.string()+"\"\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl absolute\nf 1 2 3\nusemtl korean\nf 1 3 2\n");
        UWorld original; auto* actor=new AActor(); auto* component=new UMeshComponent(); component->meshRef=obj.string(); actor->SetMesh(component); original.Spawn(actor);
        const fs::path worldPath=folder/"legacy.world"; Write(worldPath,FWorldSerializer::Save(original));
        std::unique_ptr<UWorld> loaded(FWorldSerializer::LoadEditorFile(worldPath));
        UMesh* mesh=loaded && !loaded->GetScene().Actors.empty() && loaded->GetScene().Actors[0]->mesh ? static_cast<UMesh*>(loaded->GetScene().Actors[0]->mesh->mesh) : nullptr;
        Check(mesh && mesh->materials.size()==2 && fs::path(mesh->materials[0].diffuseTexPath)==absoluteTexture && !mesh->materials[0].texData.empty(), "existing world resolves absolute UTF-8 texture and material slot");
        Check(mesh && mesh->materials.size()==2 && fs::path(mesh->materials[1].diffuseTexPath)==cpTexture && !mesh->materials[1].texData.empty(), "existing world resolves CP949 material and texture references");
        UMesh::InvalidateResolved(obj.string());
    }
    {
        const fs::path folder=root/"UnrepresentableTexture";
        const fs::path obj=folder/"model.obj";
        Write(folder/fs::path(L"\U0001F680.ppm"),"P6\n1 1\n255\nabc");
        Write(folder/"model.mtl", "newmtl unsupported\nmap_Kd \xF0\x9F\x9A\x80.ppm\nnewmtl valid\nKd 0.8 0.2 0.1\n");
        Write(obj,"mtllib model.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl unsupported\nf 1 2 3\nusemtl valid\nf 1 3 2\n");
        UMesh* mesh=nullptr;
        try { mesh=UMesh::Resolve(obj.string()); }
        catch (...) { Check(false,"unrepresentable texture does not escape mesh resolution"); }
        Check(mesh && mesh->triangleCount()==2 && mesh->materials.size()==2 && mesh->materials[1].baseColor.r>.7f,
              "unrepresentable texture leaves geometry and other materials usable");
        UMesh::InvalidateResolved(obj.string());
    }
    Write(root / "External/rollback.obj", "mtllib rollback.mtl\n");
    Write(root / "External/rollback.mtl", "newmtl x\nmap_Kd nested/new.png\nmap_Bump conflict.png\n");
    Write(root / "External/nested/new.png", "new"); Write(root / "External/conflict.png", "source");
    fs::create_directories(content/"Rollback"); Write(content/"Rollback/conflict.png", "existing");
    Check(!ImportEditorContentFile(content,root/"External/rollback.obj","Rollback",copiedEntry,copyEntryError) &&
          !fs::exists(content/"Rollback/nested") && !fs::exists(content/"Rollback/rollback.mtl"), "failed sidecar transaction removes its new folders and files");
    fs::create_directories(content / "Collision"); Write(content / "Collision/texture.png", "different");
    Check(!ImportEditorContentFile(content, root / "External/model.obj", "Collision", copiedEntry, copyEntryError) &&
          !fs::exists(content / "Collision/model.obj") && Read(content / "Collision/texture.png")=="different",
          "conflicting sidecar aborts without overwriting destination");
    fs::create_directories(content / "PrefixCollision"); Write(content / "PrefixCollision/model.mtl", "newmtl");
    Check(!ImportEditorContentFile(content, root / "External/model.obj", "PrefixCollision", copiedEntry, copyEntryError) &&
          !fs::exists(content / "PrefixCollision/model.obj"), "shorter existing sidecar is not equal to its source");
    Write(content / "PrefixCollision/model.mtl", Read(root / "External/model.mtl") + "extra");
    Check(!ImportEditorContentFile(content, root / "External/model.obj", "PrefixCollision", copiedEntry, copyEntryError) &&
          !fs::exists(content / "PrefixCollision/model.obj"), "longer existing sidecar is not equal to its source");
    const fs::path nestedWorldSave = PrepareEditorWorldSavePath(content, "Worlds/NewNested");
    const fs::path dottedWorldSave = PrepareEditorWorldSavePath(content, "Worlds/New.Version");
    Check(nestedWorldSave == content / "Worlds/NewNested.world" &&
          dottedWorldSave == content / "Worlds/New.Version.world" &&
          fs::is_directory(content / "Worlds"),
        "nested world save preparation creates its preserved parent path without changing dotted names");

    auto pickerModel = DiscoverEditorContent(content);
    const auto pickerIndex = static_cast<size_t>(std::distance(pickerModel.begin(),
        std::find_if(pickerModel.begin(), pickerModel.end(), [](const auto& asset) {
            return asset.relativePath.generic_string() == "Scripts/Top.lua";
        })));
    const fs::path stableSelection = SelectEditorScriptAsset(content, pickerModel, pickerIndex);
    Write(content / "Elsewhere.lua", "return {}\n");
    pickerModel = DiscoverEditorContent(content);
    const auto outsideIndex = static_cast<size_t>(std::distance(pickerModel.begin(),
        std::find_if(pickerModel.begin(), pickerModel.end(), [](const auto& asset) {
            return asset.relativePath.generic_string() == "Elsewhere.lua";
        })));
    Check(SelectEditorScriptAsset(content, pickerModel, outsideIndex).empty(),
        "script picker rejects Lua files outside Scripts");
    pickerModel.clear();
    Check(stableSelection == fs::absolute(content / "Scripts/Top.lua").lexically_normal(),
        "script picker returns a stable path value before its model is refreshed");

#ifndef TASK7_UCRT_FILESYSTEM_ONLY

    {
        const fs::path relative = fs::path("Scripts") / L"\U0001F680.lua";
        const fs::path scriptFile = content / relative;
        Write(scriptFile, "return {}\n");
        const std::vector<FEditorContentAsset> widePickerModel{{relative, "Script", "", false}};
        const auto picked = SelectEditorScriptAsset(content, widePickerModel, 0);
        Check(picked == fs::absolute(scriptFile).lexically_normal(),
              "both Lua pickers share native eligibility for a script outside the legacy code page");

        std::string subsystemEntry, error;
        Check(UScriptWorldSubsystem::NormalizeEntry(picked.lexically_relative(content).generic_u8string(), subsystemEntry, error) &&
              subsystemEntry == relative.generic_u8string(), "the subsystem picker accepts the selected UTF-8 entry");
        const bool scriptPayload = std::string(EditorContentDragPayloadType(widePickerModel[0], !picked.empty())) == EditorLuaAssetPayload;
        const auto payload = ResolveEditorContentPath(content, widePickerModel[0]).generic_u8string();
        UScriptComponent component;
        const auto assigned = AssignEditorLuaScript(component, fs::u8path(payload), content, {});
        Check(scriptPayload && assigned.succeeded && assigned.projectRelativePath == fs::path("Content") / relative,
              "Content Browser emits a Lua payload and Details assigns its UTF-8 path");
        FSaveArchive save;
        component.Serialize(save);
        FLoadArchive load(save.str());
        UScriptComponent restored;
        restored.Serialize(load);
        Check(restored.ScriptPath() == assigned.projectRelativePath, "world archives round-trip the wide script path");
        UScriptSubsystem scripts;
        scripts.SetProjectRoot(root);
        scripts.Init();
        Check(bool(scripts.LoadScriptAsset(restored.ScriptPath())), "the Lua cache loads the restored wide path");
        fs::remove(scriptFile);
    }

    AActor actor;
    actor.SetMesh(new UMeshComponent());
    auto& first = actor.AddComponent<UScriptComponent>();
    int destructions = 0;
    actor.AddComponent<TrackedComponent>(destructions);
    auto& second = actor.AddComponent<UScriptComponent>();
    actor.SetPhysics(new UBoxComponent());

    // Mutation caught: selecting the first component of a type instead of the exact
    // attachment identified by its stable actor component index.
    size_t firstIndex = 0, secondIndex = 0;
    for (size_t i = 0; i < actor.Components().size(); ++i)
    {
        if (actor.Components()[i].get() == &first) firstIndex = i;
        if (actor.Components()[i].get() == &second) secondIndex = i;
    }
    Check(firstIndex != secondIndex && ScriptComponentAt(actor, firstIndex) == &first &&
          ScriptComponentAt(actor, secondIndex) == &second && ScriptComponentAt(actor, firstIndex + 1) == nullptr,
        "script selection resolves the exact attachment index");

    int undoCount = 0;
    const fs::path external = root / "External Files" / "Assigned.lua";
    Write(external, "external body");
    const auto assigned = AssignEditorLuaScript(first, external, content, [&] { ++undoCount; });
    Check(assigned.succeeded && assigned.changed && assigned.validationMessage.empty() && undoCount == 1 &&
          first.ScriptPath() == fs::path("Content/Scripts/Assigned.lua") &&
          Read(content / "Scripts/Assigned.lua") == "external body",
        "external Lua assignment copies beneath Content Scripts before one undoable assignment");

    // Mutation caught: validating after changing the attachment, accepting missing,
    // directory, or non-Lua selections, or calling the undo hook for a rejected edit.
    const auto prior = first.ScriptPath();
    Write(root / "External Files" / "Wrong.txt", "not lua");
    fs::create_directories(root / "External Files" / "Folder.lua");
    const auto wrong = AssignEditorLuaScript(first, root / "External Files/Wrong.txt", content, [&] { ++undoCount; });
    const auto missing = AssignEditorLuaScript(first, root / "External Files/Missing.lua", content, [&] { ++undoCount; });
    const auto directory = AssignEditorLuaScript(first, root / "External Files/Folder.lua", content, [&] { ++undoCount; });
    Check(!wrong.succeeded && !wrong.validationMessage.empty() && !missing.succeeded &&
          !missing.validationMessage.empty() && !directory.succeeded && !directory.validationMessage.empty() &&
          first.ScriptPath() == prior && undoCount == 1,
        "invalid script choices report validation and leave the prior assignment atomic");

    UScriptComponent aliasComponent;
    const fs::path aliasPath = root / "External Files" / "Alias.lua";
    const bool madeAlias = MakeFileLink(aliasPath, externalPayload);
    const fs::path aliasedDirectoryTarget = root / "Aliased Source";
    Write(aliasedDirectoryTarget / "Alias.lua", "aliased Lua body");
    const bool madeAliasJunction = MakeDirectoryLink(root / "External Files" / "LinkedAlias", aliasedDirectoryTarget);
    const auto aliasResult = madeAlias
        ? AssignEditorLuaScript(aliasComponent, aliasPath, content, {})
        : AssignEditorLuaScript(aliasComponent,
            root / "External Files/LinkedAlias/Alias.lua", content, {});
    Check((madeAlias || madeAliasJunction) && !aliasResult.succeeded && !aliasResult.validationMessage.empty() &&
          aliasComponent.ScriptPath().empty() && !fs::exists(content / "Scripts/Payload.txt") &&
          !fs::exists(content / "Scripts/Alias.lua"),
        "assignment rejects Lua selections containing a file or directory reparse");

    const fs::path rollbackSource = root / "External Files" / "Rollback.lua";
    Write(rollbackSource, "rollback body");
    UScriptComponent rollbackComponent;
    const auto rolledBack = AssignEditorLuaScript(rollbackComponent, rollbackSource, content, [] {
        throw std::runtime_error("undo callback rejected change");
    });
    Check(!rolledBack.succeeded && !rolledBack.validationMessage.empty() &&
          rollbackComponent.ScriptPath().empty() && !fs::exists(content / "Scripts/Rollback.lua"),
        "failed component assignment rolls back an external Lua copy");

    const fs::path escapedContent = root / "Escaped Project" / "Content";
    const fs::path escapedTarget = root / "Outside Project";
    fs::create_directories(escapedContent);
    fs::create_directories(escapedTarget);
    const bool madeEscape = MakeDirectoryLink(escapedContent / "Scripts", escapedTarget);
    const fs::path escapeSource = root / "External Files" / "ReparseEscape.lua";
    Write(escapeSource, "must remain external");
    UScriptComponent escapeComponent;
    const auto escaped = madeEscape
        ? AssignEditorLuaScript(escapeComponent, escapeSource, escapedContent, {})
        : FEditorScriptAssignment{};
    Check(madeEscape && !escaped.succeeded && !escaped.validationMessage.empty() &&
          escapeComponent.ScriptPath().empty() && !fs::exists(escapedTarget / escapeSource.filename()),
        "assignment rejects a reparse-pointed Scripts directory before copying outside Content");

    const fs::path linkedProject = root / "Linked Content Project";
    const fs::path linkedContentTarget = root / "Outside Linked Content";
    fs::create_directories(linkedProject);
    fs::create_directories(linkedContentTarget);
    const bool madeContentEscape = MakeDirectoryLink(linkedProject / "Content", linkedContentTarget);
    UScriptComponent contentEscapeComponent;
    const auto contentEscaped = madeContentEscape
        ? AssignEditorLuaScript(contentEscapeComponent, escapeSource, linkedProject / "Content", {})
        : FEditorScriptAssignment{};
    Check(madeContentEscape && !contentEscaped.succeeded && !contentEscaped.validationMessage.empty() &&
          contentEscapeComponent.ScriptPath().empty() && !fs::exists(linkedContentTarget / "Scripts"),
        "assignment validates a reparse-pointed Content root before creating Scripts outside the project");

    const auto nestedAssigned = AssignEditorLuaScript(second, content / "Scripts/Nested/Deep.LUA", content,
        [&] { ++undoCount; });
    Check(nestedAssigned.succeeded && second.ScriptPath() == fs::path("Content/Scripts/Nested/Deep.LUA") &&
          Read(content / "Scripts/Nested/Deep.LUA") == "deep" && undoCount == 2,
        "existing nested Lua assignment preserves its project-relative subpath without copying");

    second.SetEnabled(false);
    second.ClearScriptPath();
    UWorld world;
    auto* savedActor = new AActor();
    savedActor->name = "Scripts";
    savedActor->AddComponent<UScriptComponent>(first);
    savedActor->AddComponent<UScriptComponent>(second);
    world.Spawn(savedActor);
    const std::string saved = FWorldSerializer::Save(world);
    std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(saved));
    const std::string resaved = loaded ? FWorldSerializer::Save(*loaded) : "";
    AActor* loadedActor = loaded && !loaded->GetScene().Actors.empty() ? loaded->GetScene().Actors.front() : nullptr;
    auto* loadedUnassigned = loadedActor ? ScriptComponentAt(*loadedActor, 2) : nullptr;
    Check(Count(saved, "Type = ScriptComponent") == 2 && Count(saved, "Script =") == 1 &&
          loadedUnassigned && loadedUnassigned->ScriptPath().empty() && !loadedUnassigned->IsEnabled() && saved == resaved,
        "clear keeps an unassigned component and omitted Script serialization is stable");

    // Mutation caught: generic erasure of aliased components, removal of a foreign
    // pointer, erasing the wrong duplicate type, or reordering survivors.
    const auto* mesh = actor.mesh;
    const auto* physics = actor.physics;
    AActor foreign;
    auto& foreignScript = foreign.AddComponent<UScriptComponent>();
    auto orphan = std::make_unique<UScriptComponent>();
    const std::vector<UActorComponent*> before = [&] {
        std::vector<UActorComponent*> value;
        for (const auto& component : actor.Components()) value.push_back(component.get());
        return value;
    }();
    Check(!actor.RemoveNonSpatialComponent(nullptr) &&
          !actor.RemoveNonSpatialComponent(&foreignScript) &&
          !actor.RemoveNonSpatialComponent(orphan.get()) &&
          !actor.RemoveNonSpatialComponent(actor.mesh) &&
          !actor.RemoveNonSpatialComponent(actor.physics) && actor.mesh == mesh && actor.physics == physics,
        "non-spatial removal rejects null foreign and specialized alias components");
    Check(actor.RemoveNonSpatialComponent(&second) &&
          actor.Components().size() == before.size() - 1 &&
          actor.Components()[0].get() == before[0] && actor.Components()[1].get() == before[1] &&
          actor.Components()[2].get() == before[2] && actor.Components()[3].get() == before[4],
        "removal destroys exactly the requested script and preserves every survivor order");
    auto* tracked = actor.Components()[2].get();
    Check(actor.RemoveNonSpatialComponent(tracked) && destructions == 1,
        "non-spatial removal destroys the owned requested component exactly once");

    // Mutation caught: editor-side assignment, scanning, saving, or removal starting
    // a Lua instance outside world BeginPlay.
    std::vector<std::string> logs;
    UScriptSubsystem scripts([&](std::string_view text) { logs.emplace_back(text); });
    scripts.SetProjectRoot(root);
    scripts.Init();
    UWorld editWorld;
    editWorld.SetScriptSubsystem(&scripts);
    auto* editing = new AActor();
    auto& editingScript = editing->AddComponent<UScriptComponent>();
    editWorld.Spawn(editing);
    AssignEditorLuaScript(editingScript, content / "Scripts/Top.lua", content, {});
    FWorldSerializer::Save(editWorld);
    editWorld.Tick(0.25f);
    editing->RemoveNonSpatialComponent(&editingScript);
    Check(logs.empty(), "all editor assignment operations remain Lua-free before Play");
    scripts.Shutdown();
#endif

    fs::remove_all(root);
    std::cout << "=== script editor workflow: " << failures << " failed ===\n";
    return failures == 0 ? 0 : 1;
}
