#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dpwim {

struct ProcessInfo {
    std::uint32_t pid = 0;
    std::wstring executable;
    std::wstring displayName;
    std::wstring path;
    std::uint32_t parentPid = 0;
};

class ProcessCatalog {
public:
    static std::vector<ProcessInfo> enumerate(const std::wstring& executable = {});
    static ProcessInfo resolve(const std::vector<ProcessInfo>& processes,
                               const ProcessInfo& selected);
    static bool matchesImage(void* process, const std::wstring& path);
};

} // namespace dpwim
