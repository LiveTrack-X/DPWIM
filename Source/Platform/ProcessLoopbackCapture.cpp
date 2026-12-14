#include "ProcessLoopbackCapture.h"

#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <utility>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::FtmBase;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;

namespace dpwim {
namespace {

class ActivationHandler final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase,
                          IActivateAudioInterfaceCompletionHandler> {
public:
    ActivationHandler()
        : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr))
    {
    }

    ~ActivationHandler() override
    {
        if (event_ != nullptr)
            CloseHandle(event_);
    }

    STDMETHODIMP ActivateCompleted(
        IActivateAudioInterfaceAsyncOperation* operation) override
    {
        HRESULT activationResult = E_UNEXPECTED;
        ComPtr<IUnknown> unknown;
        result_ = operation->GetActivateResult(&activationResult, &unknown);
        if (SUCCEEDED(result_))
            result_ = activationResult;
        if (SUCCEEDED(result_))
            result_ = unknown.As(&audioClient_);
        SetEvent(event_);
        return S_OK;
    }

    HANDLE event() const noexcept { return event_; }
    HRESULT result() const noexcept { return result_; }
    ComPtr<IAudioClient> client() const noexcept { return audioClient_; }

private:
    HANDLE event_ = nullptr;
    HRESULT result_ = E_PENDING;
    ComPtr<IAudioClient> audioClient_;
};

WAVEFORMATEXTENSIBLE makeFloatStereoFormat(std::uint32_t sampleRate)
{
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = 2;
    format.Format.nSamplesPerSec = sampleRate;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign =
        format.Format.nChannels * format.Format.wBitsPerSample / 8;
    format.Format.nAvgBytesPerSec =
        format.Format.nSamplesPerSec * format.Format.nBlockAlign;
    format.Format.cbSize =
        sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return format;
}

} // namespace

ProcessLoopbackCapture::ProcessLoopbackCapture()
    : stopEvent_(CreateEventW(nullptr, TRUE, FALSE, nullptr))
{
}

ProcessLoopbackCapture::~ProcessLoopbackCapture()
{
    stop();
    if (stopEvent_ != nullptr)
        CloseHandle(stopEvent_);
}

bool ProcessLoopbackCapture::packetHasDiscontinuity(
    std::uint32_t flags) noexcept
{
    return (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
}

bool ProcessLoopbackCapture::start(std::uint32_t targetPid,
                                   bool includeProcessTree,
                                   std::uint32_t sampleRate,
                                   AudioCallback callback)
{
    stop();
    if (targetPid == 0 || sampleRate < 8000 || !callback || !stopEvent_)
        return false;

    ResetEvent(stopEvent_);
    callback_ = std::move(callback);
    stopRequested_.store(false, std::memory_order_release);
    setStatus("Starting");
    worker_ = std::thread(
        [this, targetPid, includeProcessTree, sampleRate] {
            workerMain(targetPid, includeProcessTree, sampleRate);
        });
    return true;
}

bool ProcessLoopbackCapture::startApplication(ProcessInfo target, std::uint32_t sampleRate,
                                              AudioCallback audio, TargetCallback onTarget)
{
    stop();
    if (target.executable.empty() || sampleRate < 8000 || !audio || !onTarget || !stopEvent_)
        return false;

    ResetEvent(stopEvent_);
    callback_ = std::move(audio);
    stopRequested_.store(false, std::memory_order_release);
    setStatus("Starting");
    worker_ = std::thread(&ProcessLoopbackCapture::followApplication, this,
                          std::move(target), sampleRate, std::move(onTarget));
    return true;
}

void ProcessLoopbackCapture::followApplication(ProcessInfo target, std::uint32_t sampleRate,
                                               const TargetCallback& onTarget)
{
    // One writer per slot, including across restarts. No polling on the audio
    // or editor threads and no periodic process scans while a target is alive.
    while (!stopRequested_.load(std::memory_order_acquire)) {
        const auto match = ProcessCatalog::resolve(
            ProcessCatalog::enumerate(target.executable), target);
        target.pid = 0;
        HANDLE process = match.pid == 0 ? nullptr : OpenProcess(
            SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, match.pid);
        const bool verified = process && ProcessCatalog::matchesImage(process, match.path)
            && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        if (verified && !stopRequested_.load(std::memory_order_acquire)) {
            target.path = match.path;
            onTarget(match);
            setStatus("Starting");
            workerMain(match.pid, true, sampleRate, process);
        }
        const bool exited = !verified || WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
        if (process)
            CloseHandle(process);
        if (stopRequested_.load(std::memory_order_acquire))
            break;
        if (exited)
            setStatus("Waiting for app");
        else {
            // An activation/device error isn't an app restart. Keep the
            // verified selection while retrying, including multi-instance apps.
            target.pid = match.pid;
        }
        onTarget(target);
        if (WaitForSingleObject(stopEvent_, exited ? 1000 : 3000) != WAIT_TIMEOUT)
            break;
    }
}

void ProcessLoopbackCapture::stop() noexcept
{
    stopRequested_.store(true, std::memory_order_release);
    if (stopEvent_)
        SetEvent(stopEvent_);
    if (worker_.joinable())
        worker_.join();
    running_.store(false, std::memory_order_release);
    callback_ = {};
    setStatus("Off");
}

std::string ProcessLoopbackCapture::status() const
{
    std::lock_guard<std::mutex> lock(statusMutex_);
    return status_;
}

void ProcessLoopbackCapture::setStatus(std::string value)
{
    std::lock_guard<std::mutex> lock(statusMutex_);
    status_ = std::move(value);
}

void ProcessLoopbackCapture::workerMain(std::uint32_t targetPid,
                                        bool includeProcessTree,
                                        std::uint32_t sampleRate, void* process)
{
    const HRESULT comResult =
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        setStatus("COM initialization failed");
        return;
    }
    // Release the stream, activation operation and handler before COM
    // teardown on each iteration, including early returns.
    struct ComScope {
        bool acquired;
        ~ComScope() { if (acquired) CoUninitialize(); }
    } comScope{SUCCEEDED(comResult)};

    HANDLE sampleEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (sampleEvent == nullptr) {
        setStatus("Event creation failed");
        return;
    }

    AUDIOCLIENT_ACTIVATION_PARAMS activation{};
    activation.ActivationType =
        AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    activation.ProcessLoopbackParams.TargetProcessId = targetPid;
    activation.ProcessLoopbackParams.ProcessLoopbackMode =
        includeProcessTree
            ? PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE
            : PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;

    PROPVARIANT parameters{};
    parameters.vt = VT_BLOB;
    parameters.blob.cbSize = sizeof(activation);
    parameters.blob.pBlobData =
        reinterpret_cast<BYTE*>(&activation);

    auto handler = Make<ActivationHandler>();
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    HRESULT result = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient), &parameters, handler.Get(), &operation);

    // Stop and process exit take priority even if packets keep arriving.
    HANDLE waits[] = {stopEvent_, process, handler->event()};
    const DWORD count = process ? 3 : 2;
    waits[count - 1] = handler->event();
    const DWORD ready = WAIT_OBJECT_0 + count - 1;
    if (SUCCEEDED(result))
        result = WaitForMultipleObjects(count, waits, FALSE, 10000) == ready
            ? handler->result() : E_ABORT;

    ComPtr<IAudioClient> audioClient;
    ComPtr<IAudioCaptureClient> captureClient;
    if (SUCCEEDED(result)) {
        audioClient = handler->client();
        auto format = makeFloatStereoFormat(sampleRate);
        result = audioClient->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK
                | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
            0, 0, &format.Format, nullptr);
    }
    if (SUCCEEDED(result))
        result = audioClient->SetEventHandle(sampleEvent);
    if (SUCCEEDED(result))
        result = audioClient->GetService(IID_PPV_ARGS(&captureClient));
    if (SUCCEEDED(result))
        result = audioClient->Start();

    if (FAILED(result)) {
        setStatus("Capture activation failed: 0x"
                  + std::to_string(static_cast<unsigned long>(result)));
    } else {
        running_.store(true, std::memory_order_release);
        setStatus("Capturing");
        waits[count - 1] = sampleEvent;

        while (!stopRequested_.load(std::memory_order_acquire)) {
            const DWORD wait = WaitForMultipleObjects(count, waits, FALSE, 1000);
            if (wait == WAIT_TIMEOUT)
                continue;
            if (wait != ready)
                break;

            UINT32 packetFrames = 0;
            while (!stopRequested_.load(std::memory_order_acquire)
                   && (!process || WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
                   && SUCCEEDED(result = captureClient->GetNextPacketSize(&packetFrames))
                   && packetFrames > 0) {
                BYTE* bytes = nullptr;
                DWORD flags = 0;
                UINT64 devicePosition = 0;
                UINT64 qpcPosition = 0;
                UINT32 frames = 0;
                result = captureClient->GetBuffer(
                    &bytes, &frames, &flags, &devicePosition, &qpcPosition);
                if (FAILED(result))
                    break;

                const bool silent =
                    (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                const bool discontinuity =
                    packetHasDiscontinuity(flags);
                // Device/QPC positions are intentionally not used as a
                // measured timeline: timestamp calibration remains a separate
                // product scope, while current sync is FIFO/manual-offset based.
                callback_(silent ? nullptr
                                 : reinterpret_cast<const float*>(bytes),
                          frames, 2, silent, discontinuity);
                result = captureClient->ReleaseBuffer(frames);
                if (FAILED(result))
                    break;
            }
            if (FAILED(result)) {
                setStatus("Capture interrupted");
                break;
            }
        }
        audioClient->Stop();
    }

    running_.store(false, std::memory_order_release);
    CloseHandle(sampleEvent);
}

} // namespace dpwim
