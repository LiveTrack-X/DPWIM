#pragma once

#include "ProcessCatalog.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace dpwim {

class ProcessLoopbackCapture {
public:
    using AudioCallback = std::function<void(
        const float*, std::uint32_t, std::uint32_t, bool, bool)>;
    using TargetCallback = std::function<void(const ProcessInfo&)>;

    ProcessLoopbackCapture();
    ~ProcessLoopbackCapture();

    ProcessLoopbackCapture(const ProcessLoopbackCapture&) = delete;
    ProcessLoopbackCapture& operator=(const ProcessLoopbackCapture&) = delete;

    bool start(std::uint32_t targetPid, bool includeProcessTree,
               std::uint32_t sampleRate, AudioCallback callback);
    bool startApplication(ProcessInfo target, std::uint32_t sampleRate,
                          AudioCallback audio, TargetCallback onTarget);
    void stop() noexcept;

    static bool packetHasDiscontinuity(std::uint32_t flags) noexcept;

    bool isRunning() const noexcept
    {
        return running_.load(std::memory_order_acquire);
    }

    std::string status() const;

private:
    void workerMain(std::uint32_t targetPid, bool includeProcessTree,
                    std::uint32_t sampleRate, void* process = nullptr);
    void followApplication(ProcessInfo target, std::uint32_t sampleRate,
                           const TargetCallback& onTarget);
    void setStatus(std::string value);

    AudioCallback callback_;
    std::thread worker_;
    void* stopEvent_ = nullptr;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> running_{false};
    mutable std::mutex statusMutex_;
    std::string status_{"Off"};
};

} // namespace dpwim
