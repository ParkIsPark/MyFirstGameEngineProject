#include "UMaterial.h"
#include "Material.h"
#include "MaterialShading.h"
#include "../Render/RenderingThread.h"
#include "FArchive.h"
#include "stb_image.h"          // declarations only; impl lives in USkyHDRI.cpp

#include <unordered_map>
#include <sstream>
#include <share.h>
#include <cctype>
#include <filesystem>
#include <memory>
#include <map>
#include <mutex>
#include <unordered_set>
#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <vector>
#include <cstdio>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace
{
    namespace fs = std::filesystem;

    int ComparePath(const fs::path& a, const fs::path& b)
    {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
    }

    struct FMaterialPathLess {
        bool operator()(const fs::path& a, const fs::path& b) const { return ComparePath(a, b) == CSTR_LESS_THAN; }
    };

    struct FFileVersion {
        enum class State { Unavailable, Missing, File };
        State state = State::Unavailable;
        std::array<DWORD, 7> identityAndVersion{};
        bool operator==(const FFileVersion& rhs) const {
            return state != State::Unavailable && state == rhs.state && identityAndVersion == rhs.identityAndVersion;
        }
    };

    FFileVersion ReadFileVersion(const fs::path& path)
    {
        const HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return GetLastError() == ERROR_FILE_NOT_FOUND ? FFileVersion{FFileVersion::State::Missing} : FFileVersion{};
        BY_HANDLE_FILE_INFORMATION info{};
        const bool valid = GetFileInformationByHandle(file, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        CloseHandle(file);
        if (!valid) return {};
        return {FFileVersion::State::File, {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
            info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime, info.nFileSizeHigh, info.nFileSizeLow}};
    }

    struct FMaterialCacheEntry {
        Material* material = nullptr;
        FFileVersion source;
        // Only a conversion we wrote can authorize replacing a sibling.
        FFileVersion conversion{FFileVersion::State::Missing};
    };
    std::map<fs::path, FMaterialCacheEntry, FMaterialPathLess> GMaterials;

    fs::path MaterialKey(const fs::path& path)
    {
        return fs::absolute(path).lexically_normal().make_preferred();
    }

    fs::path NativeMaterialPath(fs::path path)
    {
        if (ComparePath(path.extension(), L".material") != CSTR_EQUAL) path.replace_extension(L".material");
        return path;
    }

    std::string lowerExt(const std::string& path)
    {
        const size_t dot = path.find_last_of('.');
        std::string e = (dot == std::string::npos) ? "" : path.substr(dot);
        for (char& c : e) c = (char)std::tolower((unsigned char)c);
        return e;
    }

    std::string dirOf(const std::string& path)
    {
        const size_t s = path.find_last_of("/\\");
        return (s == std::string::npos) ? "" : path.substr(0, s + 1);
    }

    // Minimal Wavefront .mtl reader: first material's Kd/Ks/Ns/map_Kd. map_Kd is
    // resolved relative to the .mtl's folder so a Content-copied OBJ resolves.
    void parseMtl(std::istream& f, const std::string& path, Material& m)
    {
        const std::string dir = dirOf(path);
        std::string line; bool seen = false;
        glm::vec3 kd(1.0f), ks(0.04f), ka(0.2f); float ns = 0.0f;
        while (std::getline(f, line))
        {
            std::istringstream ss(line);
            std::string tok; ss >> tok;
            if (tok == "newmtl") { if (seen) break; seen = true; }
            else if (tok == "Kd") { ss >> kd.x >> kd.y >> kd.z; }
            else if (tok == "Ks") { ss >> ks.x >> ks.y >> ks.z; }
            else if (tok == "Ka") { ss >> ka.x >> ka.y >> ka.z; }
            else if (tok == "Ns") { ss >> ns; }
            else if (tok == "map_Kd")
            {
                std::string name; std::getline(ss, name);
                const size_t a = name.find_first_not_of(" \t");
                if (a != std::string::npos) m.diffuseTexPath = dir + name.substr(a);
            }
        }
        FromPhong(m, kd, ks, ns);
    }
}

namespace
{
struct FCachedTexture {
    bool exists = false;
    std::filesystem::file_time_type stamp{};
    std::uintmax_t size = 0;
    std::uint64_t revision = 0;
    FMaterialTexturePixels pixels;
};
std::mutex GTextureMutex;
std::unordered_map<std::string, std::shared_ptr<const FCachedTexture>> GTextureCache;
std::unordered_set<std::string> GWarnedTexturePaths;
std::uint64_t GTextureRevision = 1;
UMaterial::FTextureLoadStats GTextureStats;

std::shared_ptr<const FCachedTexture> FindTexture(const std::string& path, bool& flushed)
{
    if (path.empty()) return {};
    std::unique_lock<std::mutex> guard(GTextureMutex);
    std::error_code error;
    const auto stamp = std::filesystem::last_write_time(path, error);
    bool exists = !error;
    std::uintmax_t size = 0;
    if (exists) { size = std::filesystem::file_size(path, error); exists = !error; }
    const auto found = GTextureCache.find(path);
    if (found != GTextureCache.end() && found->second->exists == exists &&
        (!exists || (found->second->stamp == stamp && found->second->size == size))) {
        ++GTextureStats.cacheHits;
        return found->second;
    }
    // stb's vertical-flip setting is process-wide in the existing image
    // loaders. Drain prior render work before decoding a new file; cache hits
    // never need a flush. Do not hold the cache mutex across the drain.
    guard.unlock();
    if (!flushed) {
        FlushRenderingCommands();
        { std::lock_guard<std::mutex> lock(GTextureMutex); ++GTextureStats.flushes; }
        flushed = true;
    }
    guard.lock();
    const auto filled = GTextureCache.find(path);
    if (filled != GTextureCache.end() && filled->second->exists == exists &&
        (!exists || (filled->second->stamp == stamp && filled->second->size == size))) {
        ++GTextureStats.cacheHits;
        return filled->second;
    }
    auto entry = std::make_shared<FCachedTexture>();
    entry->exists = exists; entry->stamp = stamp; entry->size = size; entry->revision = GTextureRevision++;
    int width = 0, height = 0, channels = 0;
    stbi_set_flip_vertically_on_load(0);
    ++GTextureStats.decodes;
    unsigned char* pixels = stbi_load(path.c_str(), &width, &height, &channels, 0);
    if (pixels) {
        entry->pixels.data.assign(pixels, pixels + static_cast<std::size_t>(width) * height * channels);
        entry->pixels.width = width; entry->pixels.height = height; entry->pixels.channels = channels;
        stbi_image_free(pixels);
    } else if (GWarnedTexturePaths.insert(path).second) {
        ++GTextureStats.warnings;
        std::fprintf(stderr, "[Material] texture load failed: %s\n", path.c_str());
    }
    GTextureCache[path] = entry;
    return entry;
}

void LoadTextures(Material& m, bool flushBeforeMutation)
{
    const std::array<std::string, 5> paths{m.diffuseTexPath, m.normalTexPath, m.ormTexPath, m.emissiveTexPath, m.displacementTexPath};
    std::array<std::shared_ptr<const FCachedTexture>, 5> entries;
    bool changed = false, flushed = false;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        entries[i] = FindTexture(paths[i], flushed);
        const auto revision = entries[i] ? entries[i]->revision : 0;
        changed |= m.loadedTexturePaths[i] != paths[i] || m.loadedTextureRevisions[i] != revision;
        const std::size_t residentBytes = i == 0 ? m.texData.size() :
            i == 1 ? m.normalPixels.data.size() : i == 2 ? m.ormPixels.data.size() :
            i == 3 ? m.emissivePixels.data.size() : m.displacementPixels.data.size();
        if (paths[i].empty()) changed |= residentBytes != 0;
        else if (entries[i]) changed |= residentBytes != entries[i]->pixels.data.size();
        // Explicit editor reload refreshes from the resident cache even if the
        // file revision is unchanged; component clones take the fast path.
        if (flushBeforeMutation && !paths[i].empty()) changed = true;
    }
    if (!changed) return;
    if (flushBeforeMutation && !flushed) {
        FlushRenderingCommands();
        std::lock_guard<std::mutex> guard(GTextureMutex); ++GTextureStats.flushes;
    }
    auto pixels = [&](std::size_t i) { return entries[i] ? entries[i]->pixels : FMaterialTexturePixels{}; };
    auto base = pixels(0);
    m.texData = std::move(base.data); m.texWidth = base.width; m.texHeight = base.height; m.texChannels = base.channels;
    m.normalPixels = pixels(1); m.ormPixels = pixels(2); m.emissivePixels = pixels(3); m.displacementPixels = pixels(4);
    for (std::size_t i = 0; i < paths.size(); ++i) {
        m.loadedTexturePaths[i] = paths[i];
        m.loadedTextureRevisions[i] = entries[i] ? entries[i]->revision : 0;
    }
    m.MarkRuntimeDirty();
}
}

void UMaterial::LoadTexture(Material& m) { LoadTextures(m, true); }
void UMaterial::LoadTextureForDeserialization(Material& m) { LoadTextures(m, false); }
UMaterial::FTextureLoadStats UMaterial::TextureLoadStats()
{
    std::lock_guard<std::mutex> guard(GTextureMutex);
    return GTextureStats;
}

namespace {
bool ReadMaterial(const std::string& path, Material& material)
{
    using FFile = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
    std::string contents;
    {
        FFile file(_wfsopen(fs::path(path).c_str(), L"rt", _SH_DENYNO), std::fclose);
        if (!file) return false;
        char buffer[4096];
        while (const auto count = std::fread(buffer, 1, sizeof(buffer), file.get()))
            contents.append(buffer, count);
        if (std::ferror(file.get())) return false;
    }
    const std::string ext = lowerExt(path);
    if (ext == ".mtl")
    {
        std::istringstream input(contents);
        parseMtl(input, path, material);
    }
    else   // .material (or anything else) -> FArchive load, tolerant of absent fields
    {
        FLoadArchive archive(contents);
        material.Serialize(archive);
    }
    UMaterial::LoadTexture(material);
    return true;
}
}

Material* UMaterial::Resolve(const std::string& path)
{
    if (path.empty()) return nullptr;
    const auto key = MaterialKey(path);
    const auto found = GMaterials.find(key);
    if (found != GMaterials.end()) return found->second.material;

    auto material = std::make_unique<Material>();
    const auto source = ReadFileVersion(key);
    const bool loaded = ReadMaterial(path, *material);
    GMaterials.emplace(key, FMaterialCacheEntry{material.get(), loaded ? source : FFileVersion{}});
    return material.release();
}

UMaterial::EBeginEditResult UMaterial::BeginEditing(const std::string& path)
{
    if (path.empty()) return EBeginEditResult::ReadFailed;
    Material* material = Resolve(path);
    const auto key = MaterialKey(path);
    auto& entry = GMaterials.at(key);
    const auto source = ReadFileVersion(key);
    if (source.state != FFileVersion::State::File) return EBeginEditResult::ReadFailed;
    const auto target = NativeMaterialPath(key);
    bool conversionMissing = false;
    if (target != key) {
        const auto conversion = ReadFileVersion(target);
        conversionMissing = conversion.state == FFileVersion::State::Missing;
        if (!conversionMissing && !(conversion == entry.conversion))
            return EBeginEditResult::ConversionTargetConflict;
    }
    if (!(source == entry.source)) {
        Material reloaded;
        if (!ReadMaterial(path, reloaded)) return EBeginEditResult::ReadFailed;
        FlushRenderingCommands();
        *material = std::move(reloaded);
        material->MarkRuntimeDirty();
        entry.source = source;
    }
    if (conversionMissing) entry.conversion = {FFileVersion::State::Missing};
    return EBeginEditResult::Ready;
}

void UMaterial::RemapCachedPaths(const fs::path& from, const fs::path& to)
{
    const fs::path source = MaterialKey(from);
    const fs::path target = to.empty() ? fs::path() : MaterialKey(to);
    std::vector<std::pair<fs::path, fs::path>> changes;
    for (const auto& entry : GMaterials) {
        auto part = entry.first.begin();
        auto prefix = source.begin();
        while (part != entry.first.end() && prefix != source.end() && ComparePath(*part, *prefix) == CSTR_EQUAL) {
            ++part;
            ++prefix;
        }
        if (prefix != source.end()) continue;
        fs::path destination = target;
        if (!destination.empty()) for (; part != entry.first.end(); ++part) destination /= *part;
        changes.emplace_back(entry.first, std::move(destination));
    }
    for (auto& change : changes) {
        auto material = GMaterials.extract(change.first);
        if (change.second.empty()) continue;
        // A sibling conversion target moves with its folder. Renaming only
        // the source does not authorize replacing an unrelated new sibling.
        if (ComparePath(change.first, source) == CSTR_EQUAL &&
            ComparePath(NativeMaterialPath(change.first), NativeMaterialPath(change.second)) != CSTR_EQUAL)
            material.mapped().conversion = {FFileVersion::State::Missing};
        GMaterials.erase(change.second);
        material.key() = std::move(change.second);
        GMaterials.insert(std::move(material));
    }
}

namespace {
using UMaterial::EEditSaveResult;

EEditSaveResult WriteMaterial(const std::string& path, const Material& m,
                              const fs::path& source = {}, const FMaterialCacheEntry* expected = nullptr)
{
    const fs::path target(path);
    const bool converting = expected && ComparePath(source, MaterialKey(target)) != CSTR_EQUAL;
    const auto filesMatch = [&] {
        return !expected || (expected->source.state == FFileVersion::State::File &&
            ReadFileVersion(source) == expected->source &&
            (!converting || ReadFileVersion(target) == expected->conversion));
    };
    if (!filesMatch()) return EEditSaveResult::ChangedOnDisk;

    FlushRenderingCommands();
    FSaveArchive ar;
    const_cast<Material&>(m).Serialize(ar);    // Serialize is read/write; saving here
    const std::string text = "MaterialFormat = 2\n" + ar.str();

    // Write a sibling temp file and replace the target only after the whole
    // file is on disk, so a failed write never truncates the existing asset.
    std::error_code ec;
    // Replacing would silently bypass a read-only asset; refuse like an in-place write.
    if (const auto st = fs::status(target, ec); !ec && fs::exists(st) &&
        (st.permissions() & fs::perms::owner_write) == fs::perms::none)
        return EEditSaveResult::Failed;
    static std::atomic<unsigned long> nextTemp{0};
    fs::path temp;
    HANDLE file = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 32; ++attempt) {
        temp = target.parent_path() / (L".material-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(nextTemp.fetch_add(1, std::memory_order_relaxed)) + L".saving");
        file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) return EEditSaveResult::Failed;
    }
    if (file == INVALID_HANDLE_VALUE) return EEditSaveResult::Failed;

    size_t offset = 0;
    while (offset < text.size()) {
        const DWORD count = static_cast<DWORD>((std::min)(text.size() - offset,
            static_cast<size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD written = 0;
        if (!WriteFile(file, text.data() + offset, count, &written, nullptr) || written == 0) break;
        offset += written;
    }
    const bool flushed = offset == text.size() && FlushFileBuffers(file);
    const bool closed = CloseHandle(file) != 0;
    const auto writtenVersion = flushed && closed ? ReadFileVersion(temp) : FFileVersion{};
    const bool changed = !filesMatch();
    const bool creating = converting && expected->conversion.state == FFileVersion::State::Missing;
    bool renamed = false;
    if (writtenVersion.state == FFileVersion::State::File && !changed) {
        if (creating) renamed = MoveFileW(temp.c_str(), target.c_str()) != 0;
        else { fs::rename(temp, target, ec); renamed = !ec; }
    }
    if (!renamed) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        return changed || !filesMatch() ? EEditSaveResult::ChangedOnDisk : EEditSaveResult::Failed;
    }

    // Keep the shared cache instance in sync with what we just wrote, so the
    // material editor's live edits and the on-disk file never diverge.
    if (Material* shared = UMaterial::Resolve(path); shared && shared != &m)
    {
        *shared = m;
        shared->MarkRuntimeDirty();
        UMaterial::LoadTexture(*shared);
    }
    GMaterials.at(MaterialKey(target)).source = writtenVersion;
    if (converting) GMaterials.at(source).conversion = writtenVersion;
    return EEditSaveResult::Saved;
}
}

bool UMaterial::Save(const std::string& path, const Material& m)
{
    return WriteMaterial(path, m) == EEditSaveResult::Saved;
}

UMaterial::EEditSaveResult UMaterial::SaveEdited(const std::string& source, const Material& m, std::string& target)
{
    if (source.empty()) return EEditSaveResult::Failed;
    const auto key = MaterialKey(source);
    const auto found = GMaterials.find(key);
    if (found == GMaterials.end()) return EEditSaveResult::ChangedOnDisk;
    target = NativeMaterialPath(source).string();
    return WriteMaterial(target, m, key, &found->second);
}
