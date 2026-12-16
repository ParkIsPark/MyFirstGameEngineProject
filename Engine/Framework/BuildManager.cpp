#include "BuildManager.h"
#include "FIniFile.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

BuildManager::~BuildManager()
{
    if (worker_.joinable()) worker_.join();
}

std::vector<std::string> BuildManager::Snapshot() const
{
    const auto entries = SnapshotEntries();
    std::vector<std::string> lines;
    lines.reserve(entries->size());
    for (const auto& entry : *entries) lines.push_back(entry->text);
    return lines;
}

std::shared_ptr<const BuildManager::LogEntries> BuildManager::SnapshotEntries() const
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!snapshot_) snapshot_ = std::make_shared<const LogEntries>(log_.begin(), log_.end());
    return snapshot_;
}

void BuildManager::Append(const std::string& text)
{
    constexpr std::size_t maxEntries = 4096, maxEntryBytes = 16384;
    LogEntry entry; entry.text=text.size() <= maxEntryBytes ? text : text.substr(0, maxEntryBytes) + " [truncated]";
    entry.rowCount += static_cast<int>(std::count(entry.text.begin(), entry.text.end(), '\n'));
    if (entry.text.rfind("[Lua]",0)==0) entry.channel = LogChannel::Lua;
    else if (entry.text.rfind("[Editor]",0)==0) entry.channel = LogChannel::Editor;
    std::string lower = entry.text;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (lower.find("error") != std::string::npos || lower.find("failed") != std::string::npos) entry.severity = LogSeverity::Error;
    else if (lower.find("warning") != std::string::npos) entry.severity = LogSeverity::Warning;
    if (entry.channel == LogChannel::Lua) {
        const auto start=entry.text.find("Content/Scripts/"), end=start==std::string::npos ? std::string::npos : entry.text.find(".lua",start);
        if (end!=std::string::npos) {
            entry.scriptPath=entry.text.substr(start,end+4-start);
            const auto location=entry.text.find(entry.scriptPath+":",end+4);
            const auto colon=location==std::string::npos ? end+4 : location+entry.scriptPath.size();
            if (colon<entry.text.size() && entry.text[colon]==':') {
                try { const int value=std::stoi(entry.text.substr(colon+1)); if (value>0) entry.line=value; } catch (...) {}
            }
        }
    }
    auto immutableEntry = std::make_shared<const LogEntry>(std::move(entry));
    std::lock_guard<std::mutex> lk(mtx_);
    log_.push_back(std::move(immutableEntry));
    if (log_.size() > maxEntries) log_.pop_front();
    snapshot_.reset();
}

void BuildManager::Clear()
{
    std::lock_guard<std::mutex> lk(mtx_);
    log_.clear();
    snapshot_.reset();
}

void BuildManager::Start(const std::string& solution, const std::string& config,
                         const std::string& target, const std::string& iniPath, bool projectOnly)
{
    if (running_) return;
    if (worker_.joinable()) worker_.join();   // reap a finished previous build

    done_ = false; success_ = false; running_ = true;

    worker_ = std::thread([this, solution, config, target, iniPath, projectOnly] {
    try {
    // MSBuild path from the engine-internal ini (fallback: rely on PATH).
    FIniFile ini;
    std::string msb;
    if (ini.LoadFromFile(iniPath.c_str())) msb = ini.GetString("Build", "MSBuildPath", "");
    const bool configured = !msb.empty();
    if (!configured) msb = "msbuild";
    char installerRoot[32768] = {};
    size_t installerLength = 0;
    if (!configured && getenv_s(&installerLength, installerRoot, sizeof(installerRoot), "ProgramFiles(x86)") == 0 && installerLength) {
        const auto vswhere = std::filesystem::path(installerRoot) / "Microsoft Visual Studio/Installer/vswhere.exe";
        std::error_code ec;
        if (std::filesystem::is_regular_file(vswhere, ec)) {
            const std::string command = "\"" + vswhere.string() + "\" -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\\**\\Bin\\MSBuild.exe";
            if (FILE* pipe = _popen(command.c_str(), "r")) {
                char path[32768] = {};
                if (std::fgets(path, sizeof(path), pipe)) {
                    std::string candidate(path);
                    while (!candidate.empty() && (candidate.back() == '\n' || candidate.back() == '\r')) candidate.pop_back();
                    if (std::filesystem::is_regular_file(candidate, ec)) msb = candidate;
                }
                _pclose(pipe);
            }
        }
    }
    for (const char* envName : {"ProgramW6432", "ProgramFiles", "ProgramFiles(x86)"}) {
        if (configured || msb != "msbuild") break;
        char root[32768] = {};
        size_t length = 0;
        if (getenv_s(&length, root, sizeof(root), envName) != 0 || length == 0) continue;
        for (const char* edition : {"Community", "Professional", "Enterprise", "BuildTools"}) {
            const auto candidate = std::filesystem::path(root) / "Microsoft Visual Studio" / "2022" / edition / "MSBuild/Current/Bin/MSBuild.exe";
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec)) { msb = candidate.string(); break; }
        }
        if (msb != "msbuild") break;
    }

    std::string cmd = "\"" + msb + "\" \"" + solution + "\"";
    if (!target.empty()) cmd += " /t:" + target;
    if (projectOnly) {
        auto dir = std::filesystem::absolute(std::filesystem::path(solution)).parent_path().generic_string() + "/";
        cmd += " /p:BuildProjectReferences=false /p:SolutionDir=\"" + dir + "\"";
    }
    cmd += " /p:Configuration=" + config + " /p:Platform=Win32 /m:1 /nr:false /v:minimal /nologo 2>&1";

    run(cmd);
    } catch (const std::exception& e) {
        Append(std::string("[BuildManager] failed to start build: ") + e.what());
        success_ = false; done_ = true; running_ = false;
    }
    });
}

void BuildManager::run(std::string cmd)
{
    auto push = [this](const std::string& s) { Append(s); };

    push("> " + cmd);

    // _popen runs the command through cmd.exe /c; wrap the whole thing in quotes
    // so the inner quoted paths survive.
    const std::string full = "\"" + cmd + "\"";
    FILE* pipe = _popen(full.c_str(), "r");
    if (!pipe)
    {
        push("[BuildManager] failed to launch MSBuild (check Config/Engine.ini MSBuildPath)");
        success_ = false; done_ = true; running_ = false;
        return;
    }

    char buf[1024];
    while (std::fgets(buf, sizeof(buf), pipe))
    {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        push(line);
    }

    const int rc = _pclose(pipe);
    success_ = (rc == 0);
    push(success_ ? "[BuildManager] BUILD SUCCEEDED" : "[BuildManager] BUILD FAILED");
    done_ = true; running_ = false;
}
