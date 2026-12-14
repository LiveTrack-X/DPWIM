#include "ProcessCatalog.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>
#include <unordered_map>
#include <utility>

namespace dpwim {
namespace {

std::wstring lower(std::wstring value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}

bool equal(const std::wstring& a, const std::wstring& b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring queryProcessPath(HANDLE process)
{
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size))
        return {};
    path.resize(size);
    return path;
}

} // namespace

bool ProcessCatalog::matchesImage(void* process, const std::wstring& path)
{
    return !path.empty() && equal(queryProcessPath(process), path);
}

std::vector<ProcessInfo> ProcessCatalog::enumerate(const std::wstring& filter)
{
    std::vector<ProcessInfo> result;
    const DWORD currentPid = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return result;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::unordered_map<DWORD, std::wstring> paths;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == 0 || entry.th32ProcessID == 4
                || entry.th32ProcessID == currentPid)
                continue;

            const std::wstring executable(entry.szExeFile);
            if (executable.empty() || (!filter.empty() && !equal(executable, filter)))
                continue;

            HANDLE process = OpenProcess(
                PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (process == nullptr)
                continue;
            auto path = queryProcessPath(process);
            CloseHandle(process);
            if (path.empty() || !equal(path.substr(path.find_last_of(L"\\/") + 1), executable))
                continue;
            paths.emplace(entry.th32ProcessID, path);
            auto displayName = executable;
            const auto lowered = lower(displayName);
            if (lowered.size() > 4
                && lowered.substr(lowered.size() - 4) == L".exe")
                displayName.resize(displayName.size() - 4);

            result.push_back({
                entry.th32ProcessID,
                executable,
                displayName,
                std::move(path), entry.th32ParentProcessID});
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    // A browser's renderer processes are already included in its root capture.
    // Independent roots with the same filename must remain distinguishable.
    result.erase(std::remove_if(result.begin(), result.end(), [&](const ProcessInfo& info) {
        const auto parent = paths.find(info.parentPid);
        return parent != paths.end() && equal(parent->second, info.path);
    }), result.end());
    if (!filter.empty())
        return result;

    std::sort(result.begin(), result.end(),
              [](const ProcessInfo& a, const ProcessInfo& b) {
                  return lower(a.displayName) < lower(b.displayName);
              });
    return result;
}

ProcessInfo ProcessCatalog::resolve(const std::vector<ProcessInfo>& processes,
                                    const ProcessInfo& selected)
{
    const ProcessInfo* match = nullptr;
    bool ambiguous = false;
    for (const auto& process : processes) {
        if (process.pid == 0 || process.pid == GetCurrentProcessId()
            || process.path.empty() || !equal(process.executable, selected.executable)
            || (!selected.path.empty() && !equal(process.path, selected.path)))
            continue;
        // Only an explicit, path-verified selection may break a tie.
        if (!selected.path.empty() && process.pid == selected.pid)
            return process;
        ambiguous |= match != nullptr;
        match = &process;
    }
    return match != nullptr && !ambiguous ? *match : ProcessInfo{};
}

} // namespace dpwim
