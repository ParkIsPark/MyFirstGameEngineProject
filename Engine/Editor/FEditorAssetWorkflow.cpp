#include "UMesh.h"
#include "FEnginePaths.h"
#include "FEditorAssetWorkflow.h"
#include "Material.h"
#include "UMaterial.h"
#include "UMeshComponent.h"
#include "UObjImporter.h"
#include "../Render/RenderingThread.h"
#include "../Core/Reflection/FClassInfo.h"
#include "../Framework/FProjectDescriptor.h"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <system_error>
#include <cstdio>
#include <mutex>
#include <thread>
#include <chrono>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <set>
#include <iomanip>
#include <map>
#include <regex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <oleauto.h>
#include <objbase.h>
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "OleAut32.lib")
#pragma comment(lib, "Shell32.lib")
#endif

namespace fs = std::filesystem;

namespace {
FEditorShellLauncher gShellLauncher;
FEditorShellVerbLauncher gShellVerbLauncher;
FVisualStudioOpenForTest gVisualStudioOpen;
struct FVisualStudioDiscovery { std::mutex mutex; fs::path executable; bool complete = false; bool testOverride = false; };
FVisualStudioDiscovery& VisualStudioDiscovery() { static auto* state = new FVisualStudioDiscovery; return *state; }
bool LaunchEditorFile(const fs::path& target, const std::wstring& args, const wchar_t* verb = L"open") {
    if (gShellVerbLauncher) return gShellVerbLauncher(target, args, verb);
    if (gShellLauncher) return gShellLauncher(target, args);
#ifdef _WIN32
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch); launch.fMask = SEE_MASK_FLAG_NO_UI;
    launch.lpVerb = verb; launch.lpFile = target.c_str();
    launch.lpParameters = args.empty() ? nullptr : args.c_str();
    launch.nShow = target.extension() == L".cmd" ? SW_HIDE : SW_SHOWNORMAL;
    return ShellExecuteExW(&launch) != FALSE;
#else
    return false;
#endif
}
#ifdef _WIN32
// Late-bound automation keeps the engine independent of a particular VS type library.
HRESULT Dispatch(IDispatch* object, const wchar_t* name, WORD flags, VARIANT* result, VARIANT* args = nullptr, UINT count = 0) {
    DISPID id; LPOLESTR member = const_cast<LPOLESTR>(name);
    HRESULT hr = object->GetIDsOfNames(IID_NULL, &member, 1, LOCALE_USER_DEFAULT, &id);
    if (FAILED(hr)) return hr;
    DISPPARAMS params{}; params.rgvarg = args; params.cArgs = count;
    return object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params, result, nullptr, nullptr);
}
IDispatch* FindVisualStudioSolution(const fs::path& solution) {
    IRunningObjectTable* rot = nullptr; IEnumMoniker* enumeration = nullptr; IBindCtx* ctx = nullptr;
    if (FAILED(GetRunningObjectTable(0, &rot))) return nullptr;
    if (FAILED(rot->EnumRunning(&enumeration)) || FAILED(CreateBindCtx(0, &ctx))) {
        if (enumeration) enumeration->Release(); rot->Release(); return nullptr;
    }
    IDispatch* found = nullptr; IMoniker* moniker = nullptr;
    while (!found && enumeration->Next(1, &moniker, nullptr) == S_OK) {
        LPOLESTR name = nullptr;
        if (SUCCEEDED(moniker->GetDisplayName(ctx, nullptr, &name)) && name && wcsstr(name, L"VisualStudio.DTE.17.0:")) {
            IUnknown* unknown = nullptr; IDispatch* dte = nullptr;
            if (SUCCEEDED(rot->GetObject(moniker, &unknown)) && unknown && SUCCEEDED(unknown->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&dte)))) {
                VARIANT sol; VariantInit(&sol); VARIANT full; VariantInit(&full);
                if (SUCCEEDED(Dispatch(dte, L"Solution", DISPATCH_PROPERTYGET, &sol)) && sol.vt == VT_DISPATCH && sol.pdispVal &&
                    SUCCEEDED(Dispatch(sol.pdispVal, L"FullName", DISPATCH_PROPERTYGET, &full)) && full.vt == VT_BSTR && full.bstrVal &&
                    _wcsicmp(fs::path(full.bstrVal).lexically_normal().c_str(), solution.lexically_normal().c_str()) == 0) {
                    found = dte; dte = nullptr;
                }
                VariantClear(&full); VariantClear(&sol); if (dte) dte->Release();
            }
            if (unknown) unknown->Release();
        }
        if (name) CoTaskMemFree(name); moniker->Release(); moniker = nullptr;
    }
    ctx->Release(); enumeration->Release(); rot->Release(); return found;
}
bool OpenVisualStudioFiles(IDispatch* dte, const std::vector<fs::path>& files) {
    VARIANT items; VariantInit(&items);
    if (FAILED(Dispatch(dte, L"ItemOperations", DISPATCH_PROPERTYGET, &items)) || items.vt != VT_DISPATCH || !items.pdispVal) { VariantClear(&items); return false; }
    bool ok = true;
    for (const auto& file : files) {
        VARIANT args[2]; VariantInit(&args[0]); VariantInit(&args[1]);
        args[0].vt = VT_BSTR; args[0].bstrVal = SysAllocString(L"{00000000-0000-0000-0000-000000000000}");
        args[1].vt = VT_BSTR; args[1].bstrVal = SysAllocString(file.c_str());
        VARIANT window; VariantInit(&window);
        if (FAILED(Dispatch(items.pdispVal, L"OpenFile", DISPATCH_METHOD, &window, args, 2))) ok = false;
        else if (window.vt == VT_DISPATCH && window.pdispVal) { VARIANT ignored; VariantInit(&ignored); Dispatch(window.pdispVal, L"Activate", DISPATCH_METHOD, &ignored); VariantClear(&ignored); }
        VariantClear(&window); VariantClear(&args[0]); VariantClear(&args[1]);
    }
    VariantClear(&items);
    VARIANT mainWindow; VariantInit(&mainWindow);
    if (SUCCEEDED(Dispatch(dte, L"MainWindow", DISPATCH_PROPERTYGET, &mainWindow)) && mainWindow.vt == VT_DISPATCH && mainWindow.pdispVal) {
        VARIANT ignored; VariantInit(&ignored); Dispatch(mainWindow.pdispVal, L"Activate", DISPATCH_METHOD, &ignored); VariantClear(&ignored);
    }
    VariantClear(&mainWindow); return ok;
}
bool ScheduleVisualStudioOpen(const fs::path& exe, const fs::path& solution, const std::vector<fs::path>& files) {
    if (gVisualStudioOpen) return gVisualStudioOpen(exe, solution, files);
    try { std::thread([exe, solution, files] {
        static std::mutex serial; std::lock_guard<std::mutex> lock(serial);
        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(initialized)) { std::fprintf(stderr, "[Editor] Visual Studio COM initialization failed\n"); return; }
        IDispatch* dte = FindVisualStudioSolution(solution);
        if (!dte) {
            if (!LaunchEditorFile(exe, L"\"" + solution.wstring() + L"\"")) {
                std::fprintf(stderr, "[Editor] Could not launch Visual Studio\n"); CoUninitialize(); return;
            }
            for (int i=0; i<120 && !dte; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(500)); dte = FindVisualStudioSolution(solution); }
        }
        if (!dte || !OpenVisualStudioFiles(dte, files)) std::fprintf(stderr, "[Editor] Could not open source in Visual Studio\n");
        if (dte) dte->Release(); CoUninitialize();
    }).detach(); return true; } catch (...) { return false; }
}
#endif
}
void SetEditorShellLauncherForTest(FEditorShellLauncher launcher) { gShellLauncher = std::move(launcher); }
void SetEditorShellVerbLauncherForTest(FEditorShellVerbLauncher launcher) { gShellVerbLauncher = std::move(launcher); }
void SetVisualStudioOpenForTest(FVisualStudioOpenForTest open) { gVisualStudioOpen = std::move(open); }
void SetVisualStudioDiscoveryForTest(const fs::path& executable, bool enabled) {
    auto& state=VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex);
    state.executable=executable; state.complete=enabled; state.testOverride=enabled;
}
bool StartVisualStudioDiscovery() {
#ifdef _WIN32
    { auto& state=VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex); if (state.testOverride) return true; }
    static std::once_flag started;
    std::call_once(started, [] {
        try { std::thread([] {
            struct FCompletion { ~FCompletion() { auto& state = VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex); state.complete = true; } } completed;
            try {
            wchar_t base[32768]{};
            const DWORD length = GetEnvironmentVariableW(L"ProgramFiles(x86)", base, 32768);
            if (!length || length >= 32768) return;
            const fs::path vswhere = fs::path(base) / L"Microsoft Visual Studio/Installer/vswhere.exe";
            std::error_code ec;
            if (!fs::is_regular_file(vswhere, ec)) return;
            SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
            HANDLE reader=nullptr, writer=nullptr;
            if (!CreatePipe(&reader, &writer, &security, 65536)) return;
            SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOW startup{}; startup.cb=sizeof(startup); startup.dwFlags=STARTF_USESTDHANDLES;
            startup.hStdOutput=writer; startup.hStdError=writer; startup.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
            PROCESS_INFORMATION process{};
            std::wstring command=L"\""+vswhere.wstring()+L"\" -latest -products * -utf8 -find Common7\\IDE\\devenv.exe";
            const BOOL launched=CreateProcessW(vswhere.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
            CloseHandle(writer);
            if (!launched) { CloseHandle(reader); return; }
            const DWORD wait=WaitForSingleObject(process.hProcess, 5000);
            if (wait != WAIT_OBJECT_0) { TerminateProcess(process.hProcess, 1); WaitForSingleObject(process.hProcess, 1000); }
            char output[32768]{}; DWORD count=0;
            if (wait==WAIT_OBJECT_0) ReadFile(reader, output, sizeof(output)-1, &count, nullptr);
            CloseHandle(reader); CloseHandle(process.hThread); CloseHandle(process.hProcess);
            if (!count) return;
            const int size=MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, output, static_cast<int>(count), nullptr, 0);
            if (!size) return;
            std::wstring value(size, L'\0'); MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, output, static_cast<int>(count), value.data(), size);
            const auto end=value.find_last_not_of(L"\r\n"); if (end==std::wstring::npos) return; value.erase(end+1);
            fs::path exe(value);
            if (!fs::is_regular_file(exe, ec)) return;
            auto& state = VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex); state.executable = std::move(exe);
            } catch (...) { }
        }).detach(); } catch (...) { auto& state = VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex); state.complete = true; }
    });
    auto& state = VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex); return state.complete;
#else
    return true;
#endif
}
bool OpenWithShell(const fs::path& path, std::string& status) {
    auto extension=path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (extension == L".lua") return EditScriptWithShell(path, status);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) { status = "File does not exist: " + path.u8string(); return false; }
    if (!LaunchEditorFile(path, {})) { status = "No application could open: " + path.u8string(); return false; }
    status.clear(); return true;
}
bool EditScriptWithShell(const fs::path& path, std::string& status) {
    try {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) { status = "Script file does not exist."; return false; }
        if (!LaunchEditorFile(path, {}, L"edit") && !LaunchEditorFile(path, {}, L"openas") &&
            !LaunchEditorFile(fs::path(L"notepad.exe"), L"\"" + path.wstring() + L"\"")) {
            status = "Could not open a script editor."; return false;
        }
        status.clear(); return true;
    } catch (...) { status = "Could not open a script editor."; return false; }
}
bool EditScriptAtLine(const fs::path& path, int line, std::string& status) {
#ifdef _WIN32
    if (line>0 && fs::is_regular_file(path)) {
        const std::wstring args=L"--goto \""+path.wstring()+L":"+std::to_wstring(line)+L"\"";
        for (const wchar_t* name : {L"code.exe", L"code.cmd"}) {
            wchar_t executable[32768]{};
            const DWORD count=SearchPathW(nullptr,name,nullptr,static_cast<DWORD>(std::size(executable)),executable,nullptr);
            if (count>0 && count<std::size(executable) && LaunchEditorFile(fs::path(executable),args)) { status.clear(); return true; }
        }
        wchar_t localAppData[32768]{};
        const DWORD count=GetEnvironmentVariableW(L"LOCALAPPDATA",localAppData,static_cast<DWORD>(std::size(localAppData)));
        if (count>0 && count<std::size(localAppData)) {
            const fs::path executable=fs::path(localAppData)/L"Programs"/L"Microsoft VS Code"/L"Code.exe";
            std::error_code ec;
            if (fs::is_regular_file(executable,ec) && LaunchEditorFile(executable,args)) { status.clear(); return true; }
        }
    }
#endif
    return EditScriptWithShell(path,status);
}
bool OpenInVisualStudio(const fs::path& sln, const fs::path* file, std::string& status) {
    std::error_code ec;
    if (!fs::is_regular_file(sln, ec)) { status = "File does not exist: " + sln.u8string(); return false; }
    if (!StartVisualStudioDiscovery()) { status = "Finding Visual Studio; try again shortly."; return false; }
    fs::path devenv;
    { auto& state = VisualStudioDiscovery(); std::lock_guard<std::mutex> lock(state.mutex); devenv = state.executable; }
    const bool missingSource=file && !file->empty() && !fs::is_regular_file(*file, ec);
    if (!devenv.empty()) {
        std::vector<fs::path> files;
        if (file && !file->empty() && !missingSource) {
            files.push_back(*file);
            fs::path header = *file; header.replace_extension(".h");
            if (fs::is_regular_file(header, ec)) files.push_back(header);
        }
#ifdef _WIN32
        if (!ScheduleVisualStudioOpen(devenv, fs::absolute(sln, ec), files)) { status = "Could not start Visual Studio integration."; return false; }
#else
        if (!LaunchEditorFile(devenv, L"\"" + sln.wstring() + L"\"")) { status = "Could not launch Visual Studio."; return false; }
#endif
        status = missingSource ? "Source file not found; opened the solution." : ""; return true;
    }
    if (!OpenWithShell(sln, status)) return false;
    if (file && !file->empty() && !missingSource) {
        if (!OpenWithShell(*file, status)) return false;
        fs::path header = *file; header.replace_extension(".h");
        std::error_code ec;
        if (fs::is_regular_file(header, ec) && !OpenWithShell(header, status)) return false;
    }
    if (missingSource) status = "Source file not found; opened the solution.";
    return true;
}

bool EditorLegacyPathFromUtf8(const std::string& utf8Path, std::string& legacyPath)
{
    try {
        legacyPath = fs::u8path(utf8Path).make_preferred().string();
        return true;
    } catch (const std::system_error&) {
        legacyPath.clear();
        std::fprintf(stderr, "[Editor] Cannot use asset path with the current code page: %s\n", utf8Path.c_str());
        return false;
    }
}

namespace
{
    std::string Lower(std::string value)
    {
        for (char& ch : value) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return value;
    }

    bool SamePathPart(const fs::path& left, const fs::path& right)
    {
#ifdef _WIN32
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
#else
        return left == right;
#endif
    }

    bool IsWithin(const fs::path& candidate, const fs::path& root)
    {
        auto child = candidate.begin();
        for (auto parent = root.begin(); parent != root.end(); ++parent, ++child)
            if (child == candidate.end() || !SamePathPart(*child, *parent)) return false;
        return true;
    }

    bool IsStrictlyWithinPhysicalRoot(const fs::path& candidate, const fs::path& root)
    {
        auto child = candidate.begin();
        auto parent = root.begin();
        for (; parent != root.end(); ++parent, ++child)
            if (child == candidate.end() || !SamePathPart(*child, *parent)) return false;
        return child != candidate.end();
    }

    bool IsWithinPhysicalRoot(const fs::path& candidate, const fs::path& root)
    {
        auto child = candidate.begin();
        for (auto parent = root.begin(); parent != root.end(); ++parent, ++child)
            if (child == candidate.end() || !SamePathPart(*child, *parent)) return false;
        return true;
    }

    bool IsSafeRelative(const fs::path& path)
    {
        if (path.empty() || path.has_root_path() || path == ".") return false;
        for (const fs::path& part : path)
            if (part.empty() || part == "." || part == "..") return false;
        return true;
    }

    bool IsReparsePoint(const fs::path& path)
    {
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
        std::error_code ec;
        return fs::is_symlink(fs::symlink_status(path, ec));
#endif
    }

    bool HasReparsePoint(const fs::path& root, const fs::path& candidate)
    {
        if (!IsWithin(candidate, root)) return true;
        fs::path current = root;
        if (IsReparsePoint(current)) return true;
        const fs::path relative = candidate.lexically_relative(root);
        for (const fs::path& part : relative)
        {
            current /= part;
            if (IsReparsePoint(current)) return true;
        }
        return false;
    }

    bool HasAnyReparsePoint(const fs::path& candidate)
    {
        fs::path current = candidate.root_path();
        for (const fs::path& part : candidate.relative_path())
        {
            current /= part;
            if (IsReparsePoint(current)) return true;
        }
        return false;
    }

    fs::path ResolveSafeContentEntry(const fs::path& contentRoot, const fs::path& relative)
    {
        if (!IsSafeRelative(relative)) return {};
        std::error_code ec;
        const fs::path root = fs::absolute(contentRoot, ec).lexically_normal();
        if (ec) return {};
        const fs::path candidate = (root / relative).lexically_normal();
        if (!IsWithin(candidate, root) || HasReparsePoint(root, candidate)) return {};
        const fs::path physicalRoot = fs::weakly_canonical(root, ec);
        if (ec) return {};
        const fs::path physicalCandidate = fs::weakly_canonical(candidate, ec);
        if (ec || !IsStrictlyWithinPhysicalRoot(physicalCandidate, physicalRoot)) return {};
        return candidate;
    }

    bool MoveContentWithoutOverwrite(const fs::path& source, const fs::path& destination,
                                     const char* action, std::string& error)
    {
#ifdef _WIN32
        if (MoveFileExW(source.c_str(), destination.c_str(), 0)) return true;
        const DWORD code = GetLastError();
        if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS)
            error = "An entry with that name already exists.";
        else
            error = std::string("Could not ") + action + " entry: " +
                std::error_code(static_cast<int>(code), std::system_category()).message();
        return false;
#else
        std::error_code ec;
        fs::rename(source, destination, ec);
        if (!ec) return true;
        error = std::string("Could not ") + action + " entry: " + ec.message();
        return false;
#endif
    }

    void Classify(const fs::path& path, std::string& category, std::string& icon)
    {
        const std::string ext = Lower(path.extension().generic_u8string());
        category = "Other"; icon = "[?]";
        if      (ext == ".world")                         { category = "World";    icon = "[W]"; }
        else if (ext == ".obj" || ext == ".fbx" || ext == ".mesh")          { category = "Mesh";     icon = "[M]"; }
        else if (ext == ".material" || ext == ".mtl")     { category = "Material"; icon = "[Mat]"; }
        else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg")
                                                               { category = "Texture";  icon = "[T]"; }
        else if (ext == ".hdr")                           { category = "HDRI";     icon = "[H]"; }
        else if (ext == ".lua")                           { category = "Script";   icon = "[Lua]"; }
    }

}

namespace
{
    void ApplyEditorMaterialDraft(Material& target, const FEditorMaterialDraft& edited,
                                  bool reloadTexture)
    {
        FlushRenderingCommands();
        target.baseColor = edited.baseColor;
        target.metallic = edited.metallic;
        target.specular = edited.specular;
        target.roughness = edited.roughness;
        target.ao = edited.ao;
        target.microOcclusion = edited.microOcclusion;
        target.normalTexPath = edited.normalTexPath;
        target.ormTexPath = edited.ormTexPath;
        target.emissiveTexPath = edited.emissiveTexPath;
        target.displacementTexPath = edited.displacementTexPath;
        target.bTessellation = edited.bTessellation;
        target.displacementMagnitude = edited.displacementMagnitude;
        target.displacementCenter = edited.displacementCenter;
        target.emissive = edited.emissive;
        target.diffuseTexPath = edited.diffuseTexPath;
        target.wrapMode = edited.wrapMode;
        target.uvTiling = edited.uvTiling;
        target.blendMode = edited.blendMode;
        target.opacity = edited.opacity;
        target.rayTracedGlass = edited.rayTracedGlass;
        target.refraction = edited.refraction;
        target.transmittanceColor = edited.transmittanceColor;
        target.transmittanceDistance = edited.transmittanceDistance;
        target.castRayTracedShadows = edited.castRayTracedShadows;
        target.twoSided = edited.twoSided;
        target.SanitizeOptics();
        if (reloadTexture) UMaterial::LoadTexture(target);
        target.MarkRuntimeDirty();
    }
}

FEditorMaterialDraft MakeEditorMaterialDraft(const Material& source)
{
    FEditorMaterialDraft draft;
    draft.baseColor = source.baseColor;
    draft.metallic = source.metallic;
    draft.specular = source.specular;
    draft.roughness = source.roughness;
    draft.ao = source.ao;
    draft.microOcclusion = source.microOcclusion;
    draft.normalTexPath = source.normalTexPath;
    draft.ormTexPath = source.ormTexPath;
    draft.emissiveTexPath = source.emissiveTexPath;
    draft.displacementTexPath = source.displacementTexPath;
    draft.bTessellation = source.bTessellation;
    draft.displacementMagnitude = source.displacementMagnitude;
    draft.displacementCenter = source.displacementCenter;
    draft.emissive = source.emissive;
    draft.diffuseTexPath = source.diffuseTexPath;
    draft.wrapMode = source.wrapMode;
    draft.uvTiling = source.uvTiling;
    draft.blendMode = source.blendMode;
    draft.opacity = source.opacity;
    draft.rayTracedGlass = source.rayTracedGlass;
    draft.refraction = source.refraction;
    draft.transmittanceColor = source.transmittanceColor;
    draft.transmittanceDistance = source.transmittanceDistance;
    draft.castRayTracedShadows = source.castRayTracedShadows;
    draft.twoSided = source.twoSided;
    return draft;
}

void CommitEditorMaterialEdit(Material& target, const FEditorMaterialDraft& edited,
                              bool reloadTexture, const std::function<void()>& beforeChange)
{
    if (beforeChange) beforeChange();
    ApplyEditorMaterialDraft(target, edited, reloadTexture);
}

void CommitEditorComponentMaterialEdit(UMeshComponent& component,
                                       const FEditorMaterialDraft& edited,
                                       bool reloadTexture,
                                       const std::function<void()>& beforeChange)
{
    if (beforeChange) beforeChange();
    if (!component.hasMaterialOverride)
    {
        // The first real edit pays for exactly one copy into component ownership;
        // idle inspector frames and subsequent scalar edits never copy pixels.
        Material localOverride = component.GetMaterial();
        ApplyEditorMaterialDraft(localOverride, edited, reloadTexture);
        component.materialOverride = std::move(localOverride);
        component.hasMaterialOverride = true;
        component.MarkRenderStateDirty();
        return;
    }
    ApplyEditorMaterialDraft(component.materialOverride, edited, reloadTexture);
    component.MarkRenderStateDirty();
}

std::vector<FEditorContentAsset> DiscoverEditorContent(const fs::path& contentRoot)
{
    std::vector<FEditorContentAsset> result;
    std::error_code ec;
    if (!fs::is_directory(contentRoot, ec)) return result;

    const fs::path lexicalRoot = fs::absolute(contentRoot, ec).lexically_normal();
    if (ec || IsReparsePoint(lexicalRoot)) return result;

    fs::recursive_directory_iterator current(lexicalRoot,
        fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && current != end)
    {
        const fs::directory_entry entry = *current;
        const bool reparse = IsReparsePoint(entry.path());
        std::error_code entryError;
        if (reparse && entry.is_directory(entryError)) current.disable_recursion_pending();
        current.increment(ec);
        if (reparse) continue;
        try {
        if (!entry.is_regular_file(entryError)) continue;
        fs::path relative = entry.path().lexically_normal().lexically_relative(lexicalRoot);
        if (!IsSafeRelative(relative)) continue;
        const fs::path resolved = ResolveSafeContentEntry(lexicalRoot, relative);
        if (resolved.empty()) continue;
        FEditorContentAsset asset;
        asset.relativePath = relative.lexically_normal();
        Classify(asset.relativePath, asset.category, asset.icon);
        std::string legacyPath;
        asset.codePageSupported = EditorLegacyPathFromUtf8(resolved.generic_u8string(), legacyPath);
        result.push_back(std::move(asset));
        } catch (const std::system_error&) {
            continue;
        }
    }

    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.relativePath.native() < right.relativePath.native();
    });
    return result;
}

fs::path ResolveEditorContentPath(const fs::path& contentRoot, const FEditorContentAsset& asset)
{
    return ResolveSafeContentEntry(contentRoot, asset.relativePath);
}

fs::path CopyEditorAssetToContent(
    const fs::path& selectedFile,
    const fs::path& contentRoot,
    bool& copied,
    std::string& error)
{
    copied = false;
    error.clear();
    std::error_code ec;
    if (selectedFile.empty() || !fs::is_regular_file(selectedFile, ec) || ec)
    {
        error = "The selected asset is not a regular file.";
        return {};
    }

    const fs::path source = fs::absolute(selectedFile, ec).lexically_normal();
    if (ec || HasAnyReparsePoint(source))
    {
        error = "The selected asset crosses a reparse point.";
        return {};
    }
    fs::create_directories(contentRoot, ec);
    if (ec)
    {
        error = "Could not create Content: " + ec.message();
        return {};
    }
    const fs::path root = fs::absolute(contentRoot, ec).lexically_normal();
    if (ec || IsReparsePoint(root))
    {
        error = "Could not resolve a safe Content directory.";
        return {};
    }
    const fs::path physicalRoot = fs::weakly_canonical(root, ec);
    if (ec)
    {
        error = "Could not resolve Content: " + ec.message();
        return {};
    }
    const fs::path physicalSource = fs::weakly_canonical(source, ec);
    if (ec)
    {
        error = "Could not resolve the selected asset: " + ec.message();
        return {};
    }

    const std::string extension = Lower(source.extension().generic_u8string());
    const bool meshFile = extension == ".obj" || extension == ".fbx" || extension == ".mesh";
    if (IsStrictlyWithinPhysicalRoot(physicalSource, physicalRoot))
    {
        const fs::path relative = FEnginePaths::RelativeOrAbsolute(source, root);
        if (!IsSafeRelative(relative) || ResolveSafeContentEntry(root, relative).empty())
        {
            error = "The selected Content asset has an unsafe identity.";
            return {};
        }
        if (!meshFile) return source;
        return contentRoot.is_relative()
            ? (contentRoot / relative).lexically_normal()
            : FEnginePaths::RelativeOrAbsolute(source, fs::current_path());
    }

    fs::path leaf=source.filename();
    for (int index=1; fs::exists(root/leaf,ec) && !ec; ++index) {
        leaf=source.stem(); leaf += "_"+std::to_string(index); leaf += source.extension().native();
    }
    const fs::path destination = root / leaf;
    if (!ec) fs::copy_file(source, destination, fs::copy_options::none, ec);
    if (ec)
    {
        error = "Could not copy the asset into Content: " + ec.message();
        return {};
    }
    copied = true;
    if (!meshFile) return destination;
    const fs::path meshRef = contentRoot.is_relative()
        ? (contentRoot / leaf).lexically_normal()
        : FEnginePaths::RelativeOrAbsolute(destination, fs::current_path());
    std::string legacyMeshRef;
    if (EditorLegacyPathFromUtf8(meshRef.generic_u8string(), legacyMeshRef))
        UMesh::InvalidateResolved(legacyMeshRef);
    return meshRef;
}

fs::path ResolveEditorContentFolder(const fs::path& contentRoot, const fs::path& relative)
{
    std::error_code ec;
    const fs::path root = fs::absolute(contentRoot, ec).lexically_normal();
    if (ec || IsReparsePoint(root)) return {};
    const fs::path path = relative.empty() ? root : ResolveSafeContentEntry(root, relative);
    return !path.empty() && fs::is_directory(path, ec) && !ec ? path : fs::path{};
}

fs::path ResolveEditorContentEntryForShell(const fs::path& root, const fs::path& entry)
{
    const fs::path path = ResolveSafeContentEntry(root, entry);
    std::error_code ec;
    return !path.empty() && fs::exists(path, ec) && !ec ? path : fs::path{};
}

bool IsEditorImportReferenceAllowed(const fs::path& source, const fs::path& base,
    const std::string& text, fs::path& relative)
{
    try {
        const auto first=text.find_first_not_of(" \t\r\n"), last=text.find_last_not_of(" \t\r\n");
        if (first==std::string::npos) return false;
        std::string spelling=text.substr(first,last-first+1);
        if (spelling.size()>=2 && spelling.front()=='"' && spelling.back()=='"') spelling=spelling.substr(1,spelling.size()-2);
        const fs::path ref=fs::u8path(spelling);
        relative=(base/ref).lexically_normal();
        const fs::path absolute=source.parent_path()/relative;
        std::error_code ec;
        return IsSafeRelative(ref) && IsSafeRelative(relative) && !HasAnyReparsePoint(absolute) && fs::is_regular_file(absolute,ec) && !ec;
    } catch (...) { return false; }
}

namespace {
bool SameImportFile(const fs::path& a, const fs::path& b)
{
    std::ifstream first(a, std::ios::binary), second(b, std::ios::binary);
    return first && second && fs::file_size(a) == fs::file_size(b) &&
        std::equal(std::istreambuf_iterator<char>(first), std::istreambuf_iterator<char>(),
                   std::istreambuf_iterator<char>(second), std::istreambuf_iterator<char>());
}

struct FStagedObjMaterial {
    fs::path file;
    std::vector<std::pair<std::string, fs::path>> maps;
    bool allMapsAccepted = true;
};

struct FObjImportStage {
    fs::path folder;
    std::vector<fs::path> files;

    ~FObjImportStage() {
        std::error_code error;
        for (const auto& file : files) fs::remove(file, error);
        if (!folder.empty()) fs::remove(folder, error);
    }

    template<class Rewrite>
    fs::path Stage(const fs::path& source, Rewrite rewrite) {
        if (folder.empty()) {
            const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto path = fs::temp_directory_path() / ("editor-obj-import-" + std::to_string(id));
            if (!fs::create_directory(path)) throw std::runtime_error("Could not stage OBJ import.");
            folder = path;
        }
        const auto staged = folder / std::to_string(files.size());
        files.push_back(staged);
        std::ifstream in(source, std::ios::binary);
        std::ofstream out(staged, std::ios::binary);
        if (!in || !out) throw std::runtime_error("Could not stage OBJ or MTL file.");
        std::string line;
        while (std::getline(in, line)) {
            if (!rewrite(line, out)) {
                out << line;
                if (!in.eof()) out.put('\n');
            }
        }
        out.close();
        if (in.bad() || !out) throw std::runtime_error("Could not read or write staged OBJ or MTL file.");
        return staged;
    }
};
}

bool ImportEditorContentFile(const fs::path& root, const fs::path& sourceFile,
    const fs::path& destination, fs::path& out, std::string& error, std::vector<fs::path>* createdPaths)
{
    out.clear(); error.clear();
    try {
        const fs::path source = fs::absolute(sourceFile).lexically_normal();
        const fs::path folder = ResolveEditorContentFolder(root, destination);
        if (source.empty() || HasAnyReparsePoint(source) || folder.empty() || HasAnyReparsePoint(folder) || !fs::is_regular_file(source)) throw std::runtime_error("Choose a safe file and destination folder.");
        fs::path leaf = source.filename();
        for (int index = 1; fs::exists(folder / leaf); ++index) {
            leaf = source.stem(); leaf += "_" + std::to_string(index); leaf += source.extension().native();
        }
        std::vector<fs::path> refs;
        std::vector<std::string> skipped;
        auto addRef = [&](const fs::path& base, const std::string& text) {
            fs::path relative;
            if (IsEditorImportReferenceAllowed(source,base,text,relative)) {
                if (std::find(refs.begin(), refs.end(), relative) == refs.end()) refs.push_back(relative);
                return relative;
            }
            if (skipped.size()<16) skipped.push_back(text);
            return fs::path();
        };
        FObjImportStage stage;
        fs::path stagedObj = source;
        std::map<fs::path, FStagedObjMaterial> stagedMaterials;
        if (Lower(source.extension().u8string()) == ".obj" && source.parent_path() != folder) {
            stagedObj = stage.Stage(source, [&](const std::string& line, std::ostream& out) {
                std::istringstream fields(line);
                std::string key, rest;
                fields >> key;
                if (key != "mtllib") return false;
                std::getline(fields >> std::ws, rest);
                for (const auto& name : ParseObjMaterialReferences(source.parent_path(), rest)) {
                    const auto relative = addRef({}, name);
                    if (!relative.empty()) out << "mtllib " << relative.generic_u8string() << '\n';
                }
                return true;
            });
            const auto materialRefs = refs;
            for (const auto& material : materialRefs) {
                const auto absolute = source.parent_path() / material;
                auto& staged = stagedMaterials[material];
                staged.file = stage.Stage(absolute, [&](const std::string& line, std::ostream& out) {
                    std::istringstream fields(line);
                    std::string key, rest;
                    fields >> key;
                    if (key.rfind("map_", 0) != 0 && key != "bump" && key != "disp") return false;
                    std::getline(fields >> std::ws, rest);
                    if (rest.empty()) return true;
                    const auto relative = addRef(material.parent_path(), ParseObjMapReference(absolute.parent_path(), rest));
                    if (!relative.empty()) {
                        staged.maps.emplace_back(rest, relative);
                        out << key << ' ' << relative.lexically_relative(material.parent_path()).generic_u8string() << '\n';
                    } else staged.allMapsAccepted = false;
                    return true;
                });
            }
        }
        std::vector<fs::path> created, createdFolders;
        try {
            std::vector<fs::path> reusedMaterials;
            for (const auto& ref : refs) {
                const fs::path relative = ref;
                if (!IsSafeRelative(relative)) throw std::runtime_error("OBJ sidecar is outside its folder.");
                fs::path relFolder = destination;
                for (const auto& part : relative.parent_path()) {
                    const fs::path next = relFolder / part;
                    if (ResolveEditorContentFolder(root, next).empty()) { fs::path made; if (!CreateEditorContentFolder(root, relFolder, part, made, error)) throw std::runtime_error(error); createdFolders.push_back(root/made); }
                    relFolder = next;
                }
                const fs::path destFolder = ResolveEditorContentFolder(root, relFolder);
                const auto staged = stagedMaterials.find(ref);
                const fs::path original = source.parent_path() / ref;
                const fs::path& from = staged == stagedMaterials.end() ? original : staged->second.file;
                const fs::path to = destFolder / relative.filename();
                if (fs::exists(to)) {
                    if (ResolveEditorContentEntryForShell(root, relFolder / relative.filename()).empty()) throw std::runtime_error("Unsafe sidecar collision.");
                    if (SameImportFile(from, to)) continue;
                    if (staged == stagedMaterials.end() || !staged->second.allMapsAccepted || !SameImportFile(original, to))
                        throw std::runtime_error("A different OBJ sidecar already exists in the destination.");
                    reusedMaterials.push_back(ref);
                } else { fs::copy_file(from, to, fs::copy_options::none); created.push_back(to); }
            }
            // Validate original map spellings after all accepted dependencies have landed.
            for (const auto& material : reusedMaterials) {
                const auto base = material.parent_path();
                for (const auto& map : stagedMaterials.at(material).maps) {
                    fs::path actual;
                    if (!IsEditorImportReferenceAllowed(folder / leaf, base, ParseObjMapReference(folder / base, map.first), actual) ||
                        actual != map.second)
                        throw std::runtime_error("An existing OBJ material resolves a different texture in the destination.");
                }
            }
            fs::copy_file(stagedObj, folder / leaf, fs::copy_options::none);
            created.push_back(folder / leaf);
            if (createdPaths) {
                createdPaths->reserve(createdPaths->size()+createdFolders.size()+created.size());
                createdPaths->insert(createdPaths->end(),createdFolders.begin(),createdFolders.end());
                createdPaths->insert(createdPaths->end(),created.begin(),created.end());
            }
        } catch (...) { std::error_code ec; for (const auto& path : created) fs::remove(path, ec); for (auto it=createdFolders.rbegin();it!=createdFolders.rend();++it) fs::remove(*it,ec); throw; }
        out = destination / leaf;
        if (!skipped.empty()) { error="Imported with missing or unsafe sidecars skipped:"; for (const auto& ref : skipped) error += " " + ref; }
        return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}

bool CopyEditorContentEntry(const fs::path& root, const fs::path& entry,
    const fs::path& destination, fs::path& out, std::string& error)
{
    const fs::path source = ResolveEditorContentEntryForShell(root, entry);
    if (source.empty()) { error = "Invalid Content source."; out.clear(); return false; }
    return ImportEditorContentFile(root, source, destination, out, error);
}

fs::path ResolveEditorEngineRoot(const fs::path& projectRoot)
{
    const fs::path root=fs::absolute(projectRoot).lexically_normal();
    std::ifstream input(root / "EngineRoot.props",std::ios::binary);
    if (!input) return root;
    const std::string xml((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    const std::string open="<EngineRootDir>", close="</EngineRootDir>";
    const auto start=xml.find(open), end=xml.find(close,start==std::string::npos?0:start+open.size());
    if (start==std::string::npos || end==std::string::npos) return root;
    const auto value=xml.substr(start+open.size(),end-start-open.size());
    if (value.empty() || value=="$(SolutionDir)") return root;
    const fs::path linked=fs::u8path(value);
    return (linked.is_absolute() ? linked : root/linked).lexically_normal();
}

bool CreateEditorCppClass(const fs::path& projectRoot, const std::string& name,
    bool component, fs::path& header, std::string& error)
{
    header.clear(); error.clear();
    fs::path sourceFile, registration, moduleFile; bool headerCreated=false, sourceCreated=false, registrationChanged=false, registrationExisted=false;
    std::string oldRegistration, newRegistration;
    auto read=[](const fs::path& file) { std::ifstream in(file,std::ios::binary); if (!in) throw std::runtime_error("Could not read " + file.filename().u8string()); return std::string(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()); };
    auto exclusive=[](const fs::path& file, const std::string& text) {
#ifdef _WIN32
        HANDLE h=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (h==INVALID_HANDLE_VALUE) return false;
        DWORD written=0; const bool ok=WriteFile(h,text.data(),static_cast<DWORD>(text.size()),&written,nullptr) && written==text.size(); CloseHandle(h);
        if (!ok) { std::error_code ec; fs::remove(file,ec); } return ok;
#else
        FILE* f=std::fopen(file.string().c_str(),"wx"); if (!f) return false;
        const bool wrote=std::fwrite(text.data(),1,text.size(),f)==text.size(); const bool ok=std::fclose(f)==0 && wrote;
        if (!ok) { std::error_code ec; fs::remove(file,ec); } return ok;
#endif
    };
    auto replace=[&](const fs::path& file,const std::string& text) {
        fs::path temp;
        for (unsigned i=0;i<1000;++i) { temp=file; temp += ".editor-tmp-" + std::to_string(i); if (exclusive(temp,text)) break; temp.clear(); }
        if (temp.empty()) throw std::runtime_error("Could not create a temporary registration file.");
#ifdef _WIN32
        const bool ok=MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
        std::error_code ec; fs::rename(temp,file,ec); const bool ok=!ec;
#endif
        if (!ok) { std::error_code ec; fs::remove(temp,ec); throw std::runtime_error("Could not update generated registration."); }
    };
    try {
        static const std::set<std::string> keywords={"alignas","alignof","and","asm","auto","bool","break","case","catch","char","class","const","constexpr","continue","default","delete","do","double","else","enum","explicit","export","extern","false","float","for","friend","goto","if","inline","int","long","namespace","new","nullptr","operator","private","protected","public","register","return","short","signed","sizeof","static","struct","switch","template","this","throw","true","try","typedef","typename","union","unsigned","using","virtual","void","volatile","while"};
        const auto asciiLetter=[](unsigned char c){return (c>='A' && c<='Z') || (c>='a' && c<='z');};
        if (name.empty() || name.size()>60 || !asciiLetter(static_cast<unsigned char>(name[0])) ||
            !std::all_of(name.begin(),name.end(),[&](unsigned char c){return asciiLetter(c) || (c>='0' && c<='9') || c=='_';}) || keywords.count(name))
            throw std::invalid_argument("Use a unique C++ identifier (letters, digits and underscore).");
        const fs::path root=fs::absolute(projectRoot).lexically_normal(), sourceDir=root / "Source";
        if (HasAnyReparsePoint(root) || HasAnyReparsePoint(sourceDir) || !fs::is_directory(sourceDir)) throw std::runtime_error("Project Source folder is unavailable or unsafe.");
        const std::string cppType=(component?"U":"A")+name, parent=component?"UActorComponent":"AActor";
        for (EClassKind kind : {EClassKind::Actor, EClassKind::Component, EClassKind::WorldSubsystem})
            if (FindClassInfo(name,kind)) throw std::runtime_error("A reflected class already uses this name.");
        fs::path engineRoot=ResolveEditorEngineRoot(root);
        const fs::path props=root / "EngineRoot.props";
        if (!fs::is_regular_file(props) && fs::is_directory(fs::current_path()/"Engine")) engineRoot=fs::current_path();
        const std::regex declaration("\\b(?:class|struct)\\s+(?:(?:\\[\\[[^\\]]*\\]\\]|ENGINE_API|ENGINE_DLL)\\s*)*"+cppType+"\\b|\\busing\\s+"+cppType+"\\s*=|\\btypedef\\b[^;{}]*\\b"+cppType+"\\s*;");
        const auto checkHeaders=[&](const fs::path& dir) {
            if (!fs::is_directory(dir)) return;
            for (fs::recursive_directory_iterator it(dir), end; it!=end; ++it) {
                if (it->is_symlink()) { if (it->is_directory()) it.disable_recursion_pending(); continue; }
                if (it->is_regular_file() && (it->path().extension()==".h" || it->path().extension()==".hpp") &&
                    std::regex_search(read(it->path()),declaration))
                    throw std::runtime_error("C++ type "+cppType+" already appears in "+it->path().u8string());
            }
        };
        checkHeaders(sourceDir); checkHeaders(engineRoot/"Engine");
        moduleFile=sourceDir / "GameModule.cpp"; registration=sourceDir / "GeneratedRegistration.cpp";
        if (HasAnyReparsePoint(moduleFile) || HasAnyReparsePoint(registration)) throw std::runtime_error("Generated registration crosses a reparse point.");
        std::string module=read(moduleFile), updatedModule=module;
        const std::string call="RegisterGeneratedClasses(registrar);";
        if (module.find(call)==std::string::npos) {
            const std::string anchor="void Startup(FModuleRegistrar& registrar) override {";
            const auto pos=updatedModule.find(anchor); if (pos==std::string::npos) throw std::runtime_error("GameModule.cpp has no supported Startup hook.");
            updatedModule.insert(pos+anchor.size(),"\n        " + call);
            const size_t prefix=updatedModule.compare(0,3,"\xef\xbb\xbf")==0 ? 3 : 0;
            updatedModule.insert(prefix,"class FModuleRegistrar;\nvoid RegisterGeneratedClasses(FModuleRegistrar&);\n");
        }
        registrationExisted=fs::exists(registration);
        oldRegistration=registrationExisted ? read(registration) : "#include \"FModuleRegistrar.h\"\n// GENERATED_CLASS_DECLARATIONS\nvoid RegisterGeneratedClasses(FModuleRegistrar& registrar) {\n    // GENERATED_CLASS_CALLS\n}\n";
        newRegistration=oldRegistration;
        const std::string declarations="// GENERATED_CLASS_DECLARATIONS", calls="// GENERATED_CLASS_CALLS";
        const auto decl=newRegistration.find(declarations), where=newRegistration.find(calls);
        if (decl==std::string::npos || where==std::string::npos || newRegistration.find("RegisterGenerated" + name + "(")!=std::string::npos)
            throw std::runtime_error("Generated registration is invalid or the class already exists.");
        newRegistration.insert(where, "RegisterGenerated" + name + "(registrar);\n    ");
        newRegistration.insert(decl, "void RegisterGenerated" + name + "(FModuleRegistrar&);\n");
        header=sourceDir / (name + ".h"); sourceFile=sourceDir / (name + ".cpp");
        const std::string typeMethod=component ? "std::string_view TypeName() const override" : "const char* TypeName() const override";
        const std::string h="#pragma once\n#include \""+parent+".h\"\n#include \"Reflection/FClassInfo.h\"\nclass "+cppType+" : public "+parent+" {\npublic:\n    "+typeMethod+" { return \""+name+"\"; }\n    static FClassInfo* StaticClassInfo();\n};\n";
        const std::string c="#include \""+name+".h\"\n#include \"Reflection/ReflectMacros.h\"\n#include \"FModuleRegistrar.h\"\nREFLECT_BEGIN("+cppType+", "+parent+", \""+name+"\")\nREFLECT_END()\nvoid RegisterGenerated"+name+"(FModuleRegistrar& registrar) {\n    registrar."+(component?"RegisterComponent":"RegisterActor")+"<"+cppType+">(\""+name+"\");\n    registrar.RegisterClassInfo("+cppType+"::StaticClassInfo());\n}\n";
        if (!exclusive(header,h)) throw std::runtime_error("Class header already exists or cannot be created."); headerCreated=true;
        if (!exclusive(sourceFile,c)) throw std::runtime_error("Class source already exists or cannot be created."); sourceCreated=true;
        if (registrationExisted && read(registration)!=oldRegistration) throw std::runtime_error("Registration changed while creating the class.");
        if (registrationExisted) replace(registration,newRegistration);
        else if (!exclusive(registration,newRegistration)) throw std::runtime_error("Could not create generated registration.");
        registrationChanged=true;
        if (updatedModule!=module) {
            if (read(moduleFile)!=module) throw std::runtime_error("GameModule.cpp changed while creating the class.");
            replace(moduleFile,updatedModule);
        }
        return true;
    } catch (const std::exception& e) {
        error=e.what(); std::error_code ec;
        if (registrationChanged) try { if (read(registration)==newRegistration) { if (registrationExisted) replace(registration,oldRegistration); else fs::remove(registration,ec); } else error += " Registration changed; restore it manually."; } catch (...) { error += " Registration rollback failed."; }
        if (sourceCreated) fs::remove(sourceFile,ec);
        if (headerCreated) fs::remove(header,ec);
        header.clear(); return false;
    }
}

bool CreateEditorContentFolder(const fs::path& root, const fs::path& parent, const fs::path& leaf,
                               fs::path& out, std::string& error)
{
    out.clear(); error.clear();
    const fs::path folder = ResolveEditorContentFolder(root, parent);
    if (folder.empty()) { error = "Invalid Content folder."; return false; }
    if (!leaf.empty() && (leaf != leaf.filename() || leaf == "." || leaf == ".."))
    { error = "The name must be one folder name."; return false; }
    std::error_code ec;
    fs::path name = leaf;
    if (name.empty()) {
        name = "NewFolder";
        for (unsigned i = 1; fs::exists(folder / name, ec) && !ec; ++i)
            name = "NewFolder" + std::to_string(i);
    }
    if (ec || !fs::create_directory(folder / name, ec) || ec)
    { error = "Could not create folder: " + (ec ? ec.message() : std::string("name already exists")); return false; }
    out = parent / name;
    return true;
}

bool RenameEditorContentEntry(const fs::path& root, const fs::path& entry, const fs::path& leaf, std::string& error)
{
    error.clear();
    if (leaf.empty() || leaf != leaf.filename() || leaf == "." || leaf == "..")
    { error = "The new name must be one filename."; return false; }
    const fs::path source = ResolveEditorContentEntryForShell(root, entry);
    const fs::path parent = ResolveEditorContentFolder(root, entry.parent_path());
    if (source.empty() || parent.empty()) { error = "Invalid Content entry."; return false; }
    const fs::path destination = parent / leaf;
    std::error_code ec;
    if (fs::exists(destination, ec) || ec) { error = "An entry with that name already exists."; return false; }
    return MoveContentWithoutOverwrite(source, destination, "rename", error);
}

bool MoveEditorContentEntry(const fs::path& root, const fs::path& entry, const fs::path& destination,
                            fs::path& out, std::string& error)
{
    out.clear(); error.clear();
    const fs::path source = ResolveEditorContentEntryForShell(root, entry);
    const fs::path folder = ResolveEditorContentFolder(root, destination);
    if (source.empty() || folder.empty()) { error = "Invalid Content entry or destination."; return false; }
    const fs::path src = entry.lexically_normal(), dst = destination.lexically_normal();
    if (src.parent_path() == dst || (fs::is_directory(source) && IsWithin(dst, src)))
    { error = "Cannot move an entry into itself or its current folder."; return false; }
    const fs::path target = folder / source.filename();
    std::error_code ec;
    if (fs::exists(target, ec) || ec) { error = "An entry with that name already exists."; return false; }
    if (!MoveContentWithoutOverwrite(source, target, "move", error)) return false;
    out = destination / source.filename();
    return true;
}

bool RenameEditorContentAsset(const fs::path& root, const FEditorContentAsset& asset,
                              const fs::path& leaf, std::string& error)
{
    return RenameEditorContentEntry(root, asset.relativePath, leaf, error);
}

bool DeleteEditorContentAsset(
    const fs::path& contentRoot,
    const FEditorContentAsset& asset,
    std::string& error)
{
    error.clear();
    const fs::path selected = ResolveSafeContentEntry(contentRoot, asset.relativePath);
    if (selected.empty())
    {
        error = "The selected asset has an unsafe Content identity.";
        return false;
    }
    std::error_code ec;
    if (!fs::is_regular_file(selected, ec) || ec || !fs::remove(selected, ec) || ec)
    {
        error = "Could not delete the selected Content asset.";
        return false;
    }
    return true;
}

fs::path SelectEditorScriptAsset(
    const fs::path& contentRoot,
    const std::vector<FEditorContentAsset>& assets,
    size_t assetIndex)
{
    if (assetIndex >= assets.size() || assets[assetIndex].category != "Script") return {};
    const auto& relative = assets[assetIndex].relativePath;
    auto first = relative.begin();
    if (first == relative.end() || !SamePathPart(*first, fs::path("Scripts")) || ++first == relative.end()) return {};
    const fs::path selected = ResolveSafeContentEntry(contentRoot, assets[assetIndex].relativePath);
    if (selected.empty() || Lower(selected.extension().generic_u8string()) != ".lua") return {};
    std::error_code ec;
    return fs::is_regular_file(selected, ec) && !ec ? selected : fs::path{};
}

const char* EditorContentDragPayloadType(const FEditorContentAsset& asset, bool eligibleScript)
{
    if (eligibleScript) return EditorLuaAssetPayload;
    if (!asset.codePageSupported) return "CONTENT_FILE";
    if (asset.category == "Mesh") return "ASSET_MESH";
    if (asset.category == "Material") return "ASSET_MAT";
    if (asset.category == "Texture" || asset.category == "HDRI") return "ASSET_TEX";
    return "CONTENT_FILE";
}

fs::path EditorWorldNameFromPath(const fs::path& contentRoot, const fs::path& worldPath)
{
    std::error_code ec;
    const fs::path root = fs::absolute(contentRoot, ec).lexically_normal();
    if (ec) return worldPath.stem();
    const fs::path candidate = fs::absolute(worldPath, ec).lexically_normal();
    if (ec || !IsWithin(candidate, root)) return worldPath.stem();
    fs::path relative = candidate.lexically_relative(root);
    if (relative.empty()) return worldPath.stem();
    relative.replace_extension();
    return relative;
}

bool EditorWorldIsContentAsset(const fs::path& contentRoot, const fs::path& worldPath)
{
    std::error_code ec;
    const fs::path root = fs::absolute(contentRoot, ec).lexically_normal();
    if (ec) return false;
    const fs::path absolute = fs::absolute(worldPath, ec).lexically_normal();
    if (ec || !IsWithin(absolute, root) || Lower(absolute.extension().u8string()) != ".world") return false;
    const fs::path safe = ResolveEditorContentEntryForShell(root, absolute.lexically_relative(root));
    return !safe.empty() && fs::is_regular_file(safe, ec) && !ec;
}

fs::path PrepareEditorWorldSavePath(const fs::path& contentRoot, const fs::path& contentRelativeStem)
{
    fs::path result = (contentRoot / contentRelativeStem).lexically_normal();
    result += ".world";
    std::error_code ec;
    fs::create_directories(result.parent_path(), ec);
    return result;
}

bool ValidateEditorStartupWorld(const fs::path& contentRoot, const std::string& stem, std::string& error)
{
    error.clear();
    if (stem.empty()) return true;
    if (!FProjectDescriptor::IsStartupWorldIniValue(stem)) {
        error = "Startup world names cannot contain #, line breaks, or leading or trailing whitespace.";
        return false;
    }
    try {
        fs::path name = fs::u8path(stem);
        if (Lower(name.extension().u8string()) == ".world") { error = "Enter the world name without .world."; return false; }
        name += ".world";
        const fs::path file = ResolveEditorContentEntryForShell(contentRoot, name);
        std::error_code ec;
        if (file.empty() || !fs::is_regular_file(file, ec) || ec) { error = "Choose an existing world under Content."; return false; }
        return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}

bool RemapEditorContentReference(const fs::path& contentRoot, const fs::path& from,
    const fs::path& to, std::string& reference)
{
    if (reference.empty() || from.empty() || to.empty()) return false;
    try {
        const fs::path original = fs::u8path(reference).lexically_normal();
        const bool absolute = original.is_absolute();
        bool projectRelative = false;
        fs::path relative = original;
        if (absolute) {
            const fs::path root = fs::absolute(contentRoot).lexically_normal();
            if (!IsWithin(original, root)) return false;
            auto child=original.begin(); for (auto parent=root.begin(); parent!=root.end(); ++parent) ++child;
            relative.clear(); for (; child!=original.end(); ++child) relative /= *child;
        } else if (!relative.empty() && SamePathPart(*relative.begin(), fs::path("Content"))) {
            fs::path tail; auto part=relative.begin(); ++part; for (; part!=relative.end(); ++part) tail /= *part;
            relative = tail; projectRelative = true;
        }
        auto part = relative.begin();
        for (const auto& expected : from) {
            if (part == relative.end() || !SamePathPart(*part, expected)) return false;
            ++part;
        }
        fs::path replacement = to;
        for (; part != relative.end(); ++part) replacement /= *part;
        if (absolute) replacement = fs::absolute(contentRoot) / replacement;
        else if (projectRelative) replacement = fs::path("Content") / replacement;
        reference = replacement.lexically_normal().generic_u8string(); return true;
    } catch (...) { return false; }
}

bool SaveEditorStartupWorldOnly(const fs::path& iniFile, const std::string& value, std::string& error)
{
    error.clear();
    try {
        if (!FProjectDescriptor::IsStartupWorldIniValue(value) || HasAnyReparsePoint(fs::absolute(iniFile))) throw std::runtime_error("Unsafe startup setting path or value.");
        std::ifstream input(iniFile,std::ios::binary); if (!input) throw std::runtime_error("Could not read startup settings.");
        std::string line, output, section; bool found=false;
        auto trimmed=[](std::string text) { const auto a=text.find_first_not_of(" \t\r"), b=text.find_last_not_of(" \t\r"); return a==std::string::npos ? std::string() : text.substr(a,b-a+1); };
        while (std::getline(input,line)) {
            const auto stripped=trimmed(line);
            if (stripped.size()>1 && stripped.front()=='[' && stripped.back()==']') section=Lower(trimmed(stripped.substr(1,stripped.size()-2)));
            const auto eq=line.find('=');
            if (section=="startup" && eq!=std::string::npos && Lower(trimmed(line.substr(0,eq)))=="defaultworld") {
                const auto comment=line.find('#',eq+1); const bool cr=!line.empty() && line.back()=='\r';
                line=line.substr(0,eq+1)+" "+value+(comment==std::string::npos ? (cr?"\r":"") : line.substr(comment)); found=true;
            }
            output+=line; output+='\n';
        }
        if (input.bad() || !found) throw std::runtime_error("Startup world setting is missing or unreadable.");
        input.close();
        fs::path temp=iniFile; temp += ".editor-startup-tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
#ifdef _WIN32
        HANDLE file=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) throw std::runtime_error("Could not stage startup settings.");
        DWORD written=0; const bool wrote=WriteFile(file,output.data(),static_cast<DWORD>(output.size()),&written,nullptr) && written==output.size(); CloseHandle(file);
        const bool ok=wrote && MoveFileExW(temp.c_str(),iniFile.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
#else
        std::ofstream stream(temp,std::ios::binary|std::ios::trunc); stream << output; stream.close(); std::error_code ec; if (stream) fs::rename(temp,iniFile,ec); const bool ok=stream && !ec;
#endif
        if (!ok) { std::error_code ec; fs::remove(temp,ec); throw std::runtime_error("Could not replace startup settings."); }
        return true;
    } catch (const std::exception& e) { error=e.what(); return false; }
}

bool DeleteEditorPlaySnapshot(const fs::path& contentRoot, const fs::path& snapshot, std::string& error)
{
    error.clear();
    try {
        const fs::path folder=fs::absolute(contentRoot).parent_path() / "Saved/PlaySessions";
        const fs::path target=fs::absolute(snapshot).lexically_normal();
        const auto leaf=target.filename().u8string();
        if (target.parent_path()!=folder.lexically_normal() || leaf.rfind("session-",0)!=0 || target.extension()!= ".world" ||
            HasAnyReparsePoint(folder) || HasAnyReparsePoint(target)) throw std::runtime_error("Invalid Play session snapshot.");
        std::error_code ec; fs::remove(target,ec); if (ec) throw std::runtime_error(ec.message());
        return true;
    } catch (const std::exception& e) { error=e.what(); return false; }
}
