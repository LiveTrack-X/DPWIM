#include "PluginProcessor.h"

#include <windows.h>

#include <iostream>
#include <string>

namespace {

// The helper never opens an audio device. Keep its process handle until
// teardown so Windows cannot reuse the first PID for the replacement.
struct SilentChild {
    SilentChild() = default;
    SilentChild(const SilentChild&) = delete;
    SilentChild& operator=(const SilentChild&) = delete;

    HANDLE stopEvent = nullptr;
    HANDLE process = nullptr;
    DWORD pid = 0;

    bool launch(const juce::String& path)
    {
        const auto eventName = "Local\\DPWIM-" + juce::Uuid().toString();
        stopEvent = CreateEventW(nullptr, TRUE, FALSE, eventName.toWideCharPointer());
        if (!stopEvent)
            return false;
        const auto command = path.quoted() + " --wait-event " + eventName;
        std::wstring arguments(command.toWideCharPointer());
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        if (!CreateProcessW(path.toWideCharPointer(), arguments.data(),
                            nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                            nullptr, nullptr, &startup, &info))
            return false;
        CloseHandle(info.hThread);
        process = info.hProcess;
        pid = info.dwProcessId;
        return true;
    }

    bool finish() const
    {
        DWORD code = 1;
        return process && SetEvent(stopEvent)
            && WaitForSingleObject(process, 3000) == WAIT_OBJECT_0
            && GetExitCodeProcess(process, &code) && code == 0;
    }

    ~SilentChild()
    {
        if (process) {
            finish();
            CloseHandle(process);
        }
        if (stopEvent)
            CloseHandle(stopEvent);
    }
};

template <typename Predicate>
bool waitFor(DPWIMAudioProcessor& processor, const char* step, Predicate ready)
{
    const auto deadline = GetTickCount64() + 10000;
    do {
        juce::Timer::callPendingTimersSynchronously();
        const auto state = processor.sourceSnapshot(0);
        if (ready(state)) {
            std::cout << step << " pid=" << state.pid
                      << " latency=" << processor.getLatencySamples() << '\n';
            return true;
        }
        juce::Thread::sleep(20);
    } while (GetTickCount64() < deadline);
    const auto state = processor.sourceSnapshot(0);
    std::cerr << "Timeout at " << step << " pid=" << state.pid
              << " status=" << state.status << " waiting=" << state.waiting
              << " muted=" << state.muted << " running=" << state.running
              << " latency=" << processor.getLatencySamples() << '\n';
    return false;
}

bool runSmoke()
{
    const auto file = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto path = file.getFullPathName();
    SilentChild first, second;
    if (!first.launch(path))
        return false;

    DPWIMAudioProcessor processor;
    processor.setSource(0, DPWIMAudioProcessor::SourceMode::Application,
                        first.pid, file.getFileName(), path);
    auto* offset = processor.parameters().getParameter("sourceOffset0");
    auto* mute = processor.parameters().getParameter("sourceMute0");
    if (!offset || !mute)
        return false;
    offset->setValueNotifyingHost(offset->convertTo0to1(-25.0f));
    processor.prepareToPlay(48000.0, 512);
    constexpr int latency = 2160; // 20 ms capture reserve + 25 ms offset.
    if (!waitFor(processor, "active", [&](const auto& s) {
            return s.pid == first.pid && s.enabled && s.running && !s.waiting
                && processor.getLatencySamples() == latency;
        }))
        return false;

    mute->setValueNotifyingHost(1.0f);
    if (!first.finish() || !waitFor(processor, "waiting", [&](const auto& s) {
            return s.pid == 0 && s.enabled && s.waiting && !s.running && s.muted
                && processor.getLatencySamples() == latency;
        }))
        return false;
    const auto reconnected = [&](const auto& s) {
        return s.pid == second.pid && s.enabled && s.running && !s.waiting
            && s.muted && processor.getLatencySamples() == latency;
    };
    if (!second.launch(path) || first.pid == second.pid
        || !waitFor(processor, "reconnected", reconnected))
        return false;

    processor.setSourceEnabled(0, false);
    const auto disabled = [&](const auto& s) {
        return !s.enabled && !s.running && !s.waiting && s.muted
            && s.path.equalsIgnoreCase(path)
            && processor.getLatencySamples() == 480;
    };
    if (!waitFor(processor, "disabled", disabled))
        return false;
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    processor.releaseResources();
    processor.setSource(0, DPWIMAudioProcessor::SourceMode::Off, 0, {});
    mute->setValueNotifyingHost(0.0f);
    processor.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    processor.prepareToPlay(48000.0, 512);
    const auto deadline = GetTickCount64() + 2200;
    while (GetTickCount64() < deadline) {
        juce::Timer::callPendingTimersSynchronously();
        if (!disabled(processor.sourceSnapshot(0))) {
            std::cerr << "Disabled source changed after restore\n";
            return false;
        }
        juce::Thread::sleep(20);
    }
    processor.setSourceEnabled(0, true);
    if (!waitFor(processor, "re-enabled", reconnected))
        return false;

    // Restoring with two matching roots must ignore even a still-live saved PID.
    juce::MemoryBlock enabledState;
    processor.getStateInformation(enabledState);
    SilentChild sibling;
    if (!sibling.launch(path))
        return false;
    processor.setStateInformation(enabledState.getData(), static_cast<int>(enabledState.getSize()));
    if (!waitFor(processor, "ambiguous", [&](const auto& s) {
            return s.enabled && s.waiting && s.pid == 0 && !s.running && s.muted
                && s.status == "Waiting for app" && processor.getLatencySamples() == latency;
        }))
        return false;
    if (!sibling.finish() || !waitFor(processor, "unique again", reconnected))
        return false;
    processor.releaseResources();
    return !processor.sourceSnapshot(0).running && second.finish();
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && std::string(argv[1]) == "--wait-event") {
        HANDLE event = OpenEventA(SYNCHRONIZE, FALSE, argv[2]);
        if (!event)
            return 2;
        const auto result = WaitForSingleObject(event, 60000);
        CloseHandle(event);
        return result == WAIT_OBJECT_0 ? 0 : 2;
    }
    juce::ScopedJuceInitialiser_GUI juce;
    // A second test parent would share the helper's image path during lookup.
    HANDLE singleRun = CreateMutexW(nullptr, FALSE, L"Local\\DPWIMReconnectSmoke");
    if (!singleRun || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (singleRun)
            CloseHandle(singleRun);
        std::cerr << "Cannot reserve an exclusive reconnect smoke run\n";
        return 2;
    }
    const bool passed = argc == 1 && runSmoke();
    CloseHandle(singleRun);
    if (!passed) {
        std::cerr << "DPWIM reconnect smoke test failed\n";
        return 1;
    }
    std::cout << "DPWIM reconnect smoke test passed\n";
    return 0;
}
