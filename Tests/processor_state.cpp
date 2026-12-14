#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "DSP/PhaseVocoderPitchShifter.h"

#include <JuceHeader.h>

#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

struct DPWIMProcessorTestAccess {
    static void writeCapturedAudio(
        DPWIMAudioProcessor& processor, int slot,
        const std::vector<float>& interleaved,
        std::uint32_t frames, std::uint32_t channels,
        bool discontinuity = false)
    {
        DPWIMAudioProcessor::ingestCapturedPacket(
            *processor.slots_[static_cast<std::size_t>(slot)],
            interleaved.data(), frames, channels,
            false, discontinuity);
    }

    static int committedBlockSafetyFrames(
        const DPWIMAudioProcessor& processor)
    {
        return processor.blockSafetyFrames_.load(
            std::memory_order_acquire);
    }

    static int pendingBlockSafetyFrames(
        const DPWIMAudioProcessor& processor)
    {
        return processor.pendingCommittedBlockSafetyFrames_.load(
            std::memory_order_acquire);
    }

    static std::uint64_t captureDiscontinuities(
        const DPWIMAudioProcessor& processor, int slot)
    {
        return processor.slots_[static_cast<std::size_t>(slot)]
            ->captureDiscontinuities.load(std::memory_order_relaxed);
    }

    static bool hostNotificationPrecedesSafetyPublication()
    {
        int sequence = 0;
        int hostNotificationSequence = 0;
        int safetyPublicationSequence = 0;
        DPWIMAudioProcessor::notifyHostThenPublishAudioSafety(
            true,
            [&] {
                hostNotificationSequence = ++sequence;
            },
            true,
            [&] {
                safetyPublicationSequence = ++sequence;
            });
        return hostNotificationSequence == 1
            && safetyPublicationSequence == 2;
    }
};

namespace {

int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void checkValue(DPWIMAudioProcessor& processor,
                const juce::String& parameterId,
                float expected)
{
    const auto* value =
        processor.parameters().getRawParameterValue(parameterId);
    check(value != nullptr, "expected parameter exists");
    if (value != nullptr)
        check(std::abs(value->load() - expected) < 0.01f,
              "parameter has the expected value");
}

void setPlainValue(DPWIMAudioProcessor& processor,
                   const juce::String& parameterId,
                   float plainValue)
{
    auto* parameter = processor.parameters().getParameter(parameterId);
    check(parameter != nullptr, "expected writable parameter exists");
    if (parameter != nullptr)
        parameter->setValueNotifyingHost(
            parameter->convertTo0to1(plainValue));
}

bool waitForLatency(DPWIMAudioProcessor& processor,
                    int expectedSamples, int timeoutMs)
{
    const auto deadline =
        juce::Time::getMillisecondCounterHiRes() + timeoutMs;
    do {
        juce::Timer::callPendingTimersSynchronously();
        if (processor.getLatencySamples() == expectedSamples)
            return true;
        juce::Thread::sleep(1);
    } while (juce::Time::getMillisecondCounterHiRes() < deadline);
    return processor.getLatencySamples() == expectedSamples;
}

void dispatchMessagesFor(int durationMs)
{
    juce::Thread::sleep(durationMs);
    juce::Timer::callPendingTimersSynchronously();
}

double toneMagnitude(const std::vector<float>& audio,
                     std::size_t start, std::size_t frames,
                     double frequency, double sampleRate)
{
    constexpr double twoPi = 6.28318530717958647692;
    double real = 0.0;
    double imaginary = 0.0;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto phase =
            twoPi * frequency * static_cast<double>(frame) / sampleRate;
        const auto sample = audio[start + frame];
        real += sample * std::cos(phase);
        imaginary -= sample * std::sin(phase);
    }
    return std::sqrt(real * real + imaginary * imaginary)
        / static_cast<double>(frames);
}

void checkExtendedSourceControls()
{
    DPWIMAudioProcessor processor;
    const auto checkRange = [&](const juce::String& id, float low, float high) {
        auto* param = processor.parameters().getParameter(id);
        check(param != nullptr && param->convertFrom0to1(0.0f) == low
                  && param->convertFrom0to1(1.0f) == high
                  && param->getNormalisableRange().interval == 0.1f,
              "host control preserves its physical range and step");
    };
    checkRange("dryGain", -60.0f, 12.0f);
    checkRange("targetLatency", 10.0f, 250.0f);
    for (int index = 0; index < DPWIMAudioProcessor::kSourceSlots; ++index) {
        const auto slot = juce::String(index);
        checkRange("sourceGain" + slot, -60.0f, 12.0f);
        checkRange("sourceOffset" + slot, -200.0f, 200.0f);
        checkRange("sourceBoost" + slot, 0.0f, 12.0f);
        checkRange("sourceOffsetExtra" + slot, -300.0f, 300.0f);
        checkValue(processor, "sourceBoost" + slot, 0.0f);
        checkValue(processor, "sourceOffsetExtra" + slot, 0.0f);
    }

    // Two synthetic sources, no live process. At opposite limits the
    // later source must read a full second behind the earlier one.
    for (int index : {0, 1})
        processor.setSource(index, DPWIMAudioProcessor::SourceMode::Application, 0, {});
    setPlainValue(processor, "sourceGain1", 12.0f);
    setPlainValue(processor, "sourceBoost1", 12.0f);
    setPlainValue(processor, "sourceOffset1", 200.0f);
    setPlainValue(processor, "sourceOffsetExtra1", 300.0f);
    processor.prepareToPlay(48000.0, 512);
    check(processor.getLatencySamples() == 960,
          "+500 ms leaves the common 20 ms delay unchanged");
    setPlainValue(processor, "sourceOffset0", -200.0f);
    setPlainValue(processor, "sourceOffsetExtra0", -300.0f);
    check(processor.getLatencySamples() == 24960
              && processor.latencySnapshot().samples == 24960,
          "-500 ms adds 24000 samples to PDC and footer");

    constexpr int lateFill = 48960;
    constexpr int captured = lateFill + 512;
    std::vector<float> packets(captured * 2, 0.0f);
    constexpr int impulse = 256; // Past the capture fade-in.
    packets[(512 + impulse) * 2] = 0.01f;
    packets[(512 + impulse) * 2 + 1] = 0.02f;
    DPWIMProcessorTestAccess::writeCapturedAudio(processor, 1, packets, captured, 2);
    juce::AudioBuffer<float> output(2, 512);
    juce::MidiBuffer midi;
    output.clear();
    processor.processBlock(output, midi);
    const auto boosted = 0.01f * std::pow(10.0f, 24.0f / 20.0f);
    check(std::abs(output.getSample(0, impulse) - boosted) < 0.00001f
              && std::abs(output.getSample(1, impulse) - 2 * boosted) < 0.00001f,
          "opposite offsets read the expected stereo samples at +24 dB");
    const auto levels = processor.levelSnapshot();
    check(std::abs(levels.sources[1][0] - boosted) < 0.00001f
              && std::abs(levels.mainOutput[1] - 2 * boosted) < 0.00001f,
          "source and output meters include the boost");
    processor.setSourceEnabled(0, false);
    check(processor.getLatencySamples() == 960,
          "a disabled -500 ms source stops rebasing other paths");
    processor.releaseResources();
}

void checkSourceMute()
{
    DPWIMAudioProcessor processor;
    for (int slot : {0, 1})
        processor.setSource(slot, DPWIMAudioProcessor::SourceMode::Application, 0, {});
    setPlainValue(processor, "sourceOffset0", -25.0f);
    setPlainValue(processor, "sourceGain0", -6.0f);
    setPlainValue(processor, "sourceMute0", 1.0f);
    constexpr int frames = 128;
    processor.prepareToPlay(48000.0, frames);

    // Seed the 20 ms and 45 ms buffers. Source 2 plays on both channels,
    // while Dry plays on the left only so both paths can be checked.
    const auto feed = [&](int slot, int count, float level) {
        const std::vector<float> samples(count * 2, level);
        DPWIMProcessorTestAccess::writeCapturedAudio(
            processor, slot, samples, count, 2);
    };
    feed(0, 960, 0.5f);
    feed(1, 2160, 0.125f);
    juce::AudioBuffer<float> output(2, frames);
    juce::MidiBuffer midi;
    const auto render = [&](float level, int packetFrames) {
        if (packetFrames > 0)
            feed(0, packetFrames, level);
        feed(1, frames, 0.125f);
        output.clear();
        for (int i = 0; i < frames; ++i)
            output.setSample(0, i, 0.0625f);
        processor.processBlock(output, midi);
    };
    for (int block = 0; block < 18; ++block) {
        render(0.5f, frames);
        check(processor.levelSnapshot().sources[0][0] == 0.0f
                  && output.getMagnitude(1, 0, frames) <= 0.12501f,
              "Mute active before prepare never leaks audio");
    }

    const auto checkRamp = [&](bool mute, float level) {
        setPlainValue(processor, "sourceMute0", mute ? 1.0f : 0.0f);
        const float peak = level * juce::Decibels::decibelsToGain(-6.0f);
        bool aligned = true;
        for (int block = 0; block < 2; ++block) {
            render(level, frames);
            for (int i = 0; i < frames; ++i) {
                const float ramp = std::min(1.0f, (block * frames + i) / 240.0f);
                const float mixed = 0.125f + peak * (mute ? 1.0f - ramp : ramp);
                aligned = aligned
                    && std::abs(output.getSample(0, i) - mixed - 0.0625f) < 0.002f
                    && std::abs(output.getSample(1, i) - mixed) < 0.002f;
            }
        }
        check(aligned, "5 ms source fade spans callbacks and preserves Dry and Source 2");
        check(processor.sourceSnapshot(0).enabled
                  && processor.getLatencySamples() == 2160
                  && processor.latencySnapshot().samples == 2160,
              "Mute preserves capture enablement, negative offset and PDC");
    };
    checkRamp(false, 0.5f);
    checkRamp(true, 0.5f);
    const auto fadingPeak = processor.levelSnapshot().sources[0][0];
    render(-0.75f, 0);
    check(std::abs(processor.sourceSnapshot(0).fillFrames - (960 - frames)) < 0.1,
          "the muted source still consumes its capture FIFO");
    render(-0.75f, 2 * frames);
    for (int block = 0; block < 8; ++block) {
        render(-0.75f, frames);
        check(std::abs(output.getSample(0, 0) - 0.1875f) < 0.00001f
                  && std::abs(output.getSample(1, 0) - 0.125f) < 0.00001f,
              "muted source contributes nothing to the ongoing mix");
    }
    const auto mutedPeak = processor.levelSnapshot().sources[0][0];
    check(mutedPeak > 0.0f && mutedPeak < fadingPeak,
          "post-mute meter keeps its normal release");
    checkValue(processor, "sourceGain0", -6.0f);
    checkValue(processor, "sourceOffset0", -25.0f);
    checkRamp(false, -0.75f); // Stale audio would have the opposite polarity.
    processor.setSourceEnabled(1, false); // Isolate the returning source on the right.
    setPlainValue(processor, "sourceMute0", 1.0f);
    output.clear();
    processor.processBlockBypassed(output, midi);
    render(-0.75f, frames);
    check(output.getMagnitude(1, 0, frames) == 0.0f,
          "mute set during host bypass does not leak a fade on return");
    processor.releaseResources();
}

void checkPitchShifter()
{
    constexpr double sampleRate = 48000.0;
    constexpr std::size_t frames = 96000;
    constexpr double twoPi = 6.28318530717958647692;
    std::vector<float> audio(frames);
    for (std::size_t frame = 0; frame < frames; ++frame)
        audio[frame] = static_cast<float>(
            0.25 * std::sin(
                       twoPi * 440.0 * static_cast<double>(frame)
                       / sampleRate));

    dpwim::PhaseVocoderPitchShifter shifter;
    shifter.prepare(sampleRate);
    for (std::size_t start = 0; start < frames; start += 512) {
        const auto block = static_cast<int>(
            std::min<std::size_t>(512, frames - start));
        float* channel = audio.data() + start;
        float* channels[] = {channel};
        shifter.process(channels, 1, block, 2.0);
    }

    const auto analysisStart = frames - 24000;
    const auto shifted = toneMagnitude(
        audio, analysisStart, 24000, 880.0, sampleRate);
    const auto original = toneMagnitude(
        audio, analysisStart, 24000, 440.0, sampleRate);
    check(std::isfinite(shifted) && shifted > 0.01,
          "pitch shifter produces finite shifted audio");
    check(shifted > original * 2.0,
          "one-octave transpose moves energy from 440 to 880 Hz");
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI initialiseJuce;
    DPWIMAudioProcessor source;
    const auto* baseLatencyParameter =
        source.parameters().getParameter("targetLatency");
    check(baseLatencyParameter != nullptr,
          "base latency keeps the targetLatency parameter ID");
    if (baseLatencyParameter != nullptr)
        check(baseLatencyParameter->getName(64) == "Base Latency",
              "base latency exposes the revised host-visible name");
    check(
        DPWIMAudioProcessorEditor::formatLatencySummary(
            35.0, 25.0, 1680)
            == "OUT 35.0 ms | SYNC +25.0 ms | 1680 smp",
        "latency summary uses the documented display format");
    check(
        DPWIMAudioProcessorEditor::kMeterRefreshHz == 60
            && DPWIMAudioProcessorEditor::kControlRefreshHz == 5,
        "meters refresh at 60 Hz while control state remains at 5 Hz");
    check(
        DPWIMLevelMeter::kPeakHoldTicks
                == DPWIMLevelMeter::kRefreshHz
            && DPWIMLevelMeter::kClipHoldTicks
                == DPWIMLevelMeter::kRefreshHz * 2,
        "peak and clip hold durations remain one and two seconds");
    check(
        dpwim::UpdateChecker::isNewerVersion("0.2.3", "v0.2.4"),
        "update checker accepts a newer patch release");
    check(
        dpwim::UpdateChecker::isNewerVersion("0.9.9", "v0.10.0"),
        "update checker compares numeric version components");
    check(
        !dpwim::UpdateChecker::isNewerVersion("0.2.3", "v0.2.3")
            && !dpwim::UpdateChecker::isNewerVersion(
                "0.2.3", "v0.2.2"),
        "update checker rejects equal and older releases");

    checkValue(source, "targetLatency", 10.0f);
    checkValue(source, "dryEnabled", 1.0f);
    checkValue(source, "bypass", 0.0f);
    check(
        source.getBypassParameter() == nullptr,
        "host bypass remains separate from the persistent DPWIM bypass");
    const auto initialLevels = source.levelSnapshot();
    check(initialLevels.dry[0] == 0.0f
              && initialLevels.dry[1] == 0.0f,
          "level meters start silent");
    check(initialLevels.mainOutput[0] == 0.0f
              && initialLevels.mainOutput[1] == 0.0f,
          "main output meter starts silent");
    for (int slot = 0; slot < DPWIMAudioProcessor::kSourceSlots; ++slot)
        checkValue(
            source, "sourceGain" + juce::String(slot), 0.0f);
    for (int slot = 0; slot < DPWIMAudioProcessor::kSourceSlots; ++slot) {
        checkValue(source, "sourceMute" + juce::String(slot), 0.0f);
        checkValue(
            source, "sourceTranspose" + juce::String(slot), 0.0f);
        checkValue(
            source, "sourceFinePitch" + juce::String(slot), 0.0f);
    }

    source.setSource(
        1, DPWIMAudioProcessor::SourceMode::Application,
        4242, "example.exe");
    setPlainValue(source, "sourceOffset1", -25.0f);
    const auto rebasedLatency = source.latencySnapshot();
    check(std::abs(rebasedLatency.targetMs - 10.0) < 0.01,
          "target latency remains the configured safety buffer");
    check(std::abs(rebasedLatency.syncAdditionMs - 35.0) < 0.01,
          "capture safety and negative offset add common sync latency");
    check(std::abs(rebasedLatency.effectiveMs - 45.0) < 0.01,
          "effective latency includes capture safety and offset rebase");
    check(rebasedLatency.samples == 2160,
          "effective latency reports rounded host samples");
    source.setSourceEnabled(1, false);
    const auto disabledLatency = source.latencySnapshot();
    check(std::abs(disabledLatency.effectiveMs - 10.0) < 0.01,
          "disabled source does not increase effective latency");

    DPWIMAudioProcessor timingProcessor;
    timingProcessor.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application,
        0, {});
    setPlainValue(timingProcessor, "sourceOffset0", -25.0f);
    timingProcessor.prepareToPlay(48000.0, 512);
    constexpr int rebasedBlockSafeLatency = 2160;
    check(timingProcessor.getLatencySamples() == rebasedBlockSafeLatency,
          "processor reports effective rebased latency to the host");
    const auto preparedRebasedLatency =
        timingProcessor.latencySnapshot();
    check(std::abs(preparedRebasedLatency.targetMs - 10.0) < 0.01
              && std::abs(
                     preparedRebasedLatency.syncAdditionMs
                     - 35.0)
                  < 0.01
              && std::abs(
                     preparedRebasedLatency.effectiveMs
                     - 45.0)
                  < 0.01
              && preparedRebasedLatency.samples
                  == rebasedBlockSafeLatency,
          "UI latency snapshot uses the host and audio-path timeline");
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    int impulseFrame = -1;
    for (int block = 0; block < 5; ++block) {
        audio.clear();
        if (block == 0) {
            audio.setSample(0, 0, 0.5f);
            audio.setSample(1, 0, 0.5f);
        }
        timingProcessor.processBlock(audio, midi);
        for (int frame = 0; frame < audio.getNumSamples(); ++frame) {
            if (impulseFrame < 0
                && std::abs(audio.getSample(0, frame)) > 0.4f)
                impulseFrame = block * 512 + frame;
        }
    }
    check(impulseFrame == rebasedBlockSafeLatency,
          "dry path follows the effective rebased latency");
    const auto delayedLevels = timingProcessor.levelSnapshot();
    check(delayedLevels.dry[0] > 0.45f
              && delayedLevels.dry[1] > 0.45f,
          "dry level snapshot follows the delayed post-gain path");
    check(delayedLevels.mainOutput[0] > 0.45f
              && delayedLevels.mainOutput[1] > 0.45f,
          "main output snapshot follows the final normal mix");
    timingProcessor.releaseResources();

    DPWIMAudioProcessor blockSafeProcessor;
    blockSafeProcessor.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application,
        0, {});
    blockSafeProcessor.prepareToPlay(48000.0, 512);
    constexpr int preparedBlockSafetyFrames = 514;
    constexpr int captureStabilityLatency = 960;
    check(
        blockSafeProcessor.getLatencySamples() == captureStabilityLatency,
        "active capture timeline includes shared-mode jitter safety");
    int blockSafeImpulseFrame = -1;
    for (int block = 0; block < 3; ++block) {
        audio.clear();
        if (block == 0) {
            audio.setSample(0, 0, 0.5f);
            audio.setSample(1, 0, 0.5f);
        }
        blockSafeProcessor.processBlock(audio, midi);
        for (int frame = 0; frame < audio.getNumSamples(); ++frame)
            if (blockSafeImpulseFrame < 0
                && std::abs(audio.getSample(0, frame)) > 0.4f)
                blockSafeImpulseFrame =
                    block * audio.getNumSamples() + frame;
    }
    check(
        blockSafeImpulseFrame == captureStabilityLatency,
        "capture-stable Dry delay matches the latency reported to the host");
    blockSafeProcessor.releaseResources();

    DPWIMAudioProcessor observedBlockProcessor;
    observedBlockProcessor.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application,
        0, {});
    setPlainValue(
        observedBlockProcessor, "dryEnabled", 0.0f);
    observedBlockProcessor.prepareToPlay(48000.0, 256);
    check(
        observedBlockProcessor.getLatencySamples()
            == captureStabilityLatency,
        "active capture preflights a shared-mode jitter reserve");
    std::vector<float> capturedAudio(8192, 1.0f);

    DPWIMAudioProcessor captureJitterProcessor;
    captureJitterProcessor.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application,
        0, {});
    setPlainValue(
        captureJitterProcessor, "dryEnabled", 0.0f);
    captureJitterProcessor.prepareToPlay(48000.0, 256);
    check(
        captureJitterProcessor.getLatencySamples()
            == captureStabilityLatency,
        "active capture reserves 20 ms at 48 kHz");
    std::vector<float> delayedCapturePacket(2880, 1.0f);
    DPWIMProcessorTestAccess::writeCapturedAudio(
        captureJitterProcessor, 0, delayedCapturePacket, 1440, 2);
    bool captureSurvivedLatePacket = true;
    juce::AudioBuffer<float> jitterAudio(2, 256);
    for (int block = 0; block < 3; ++block) {
        jitterAudio.clear();
        captureJitterProcessor.processBlock(jitterAudio, midi);
        captureSurvivedLatePacket =
            captureSurvivedLatePacket
            && jitterAudio.getMagnitude(
                   0, 0, jitterAudio.getNumSamples()) > 0.9f;
    }
    check(
        captureSurvivedLatePacket,
        "active capture survives one late shared-mode packet");
    captureJitterProcessor.releaseResources();

    DPWIMAudioProcessor flaggedPacketProcessor;
    flaggedPacketProcessor.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application,
        0, {});
    setPlainValue(
        flaggedPacketProcessor, "dryEnabled", 0.0f);
    flaggedPacketProcessor.prepareToPlay(48000.0, 512);
    std::vector<float> flaggedPacketAudio(8192, 0.75f);
    DPWIMProcessorTestAccess::writeCapturedAudio(
        flaggedPacketProcessor, 0, flaggedPacketAudio, 4096, 2);
    juce::AudioBuffer<float> flaggedAudio(2, 512);
    flaggedAudio.clear();
    flaggedPacketProcessor.processBlock(flaggedAudio, midi);
    check(
        flaggedAudio.getMagnitude(
            0, 0, flaggedAudio.getNumSamples()) > 0.7f,
        "capture is primed before a flagged packet");
    DPWIMProcessorTestAccess::writeCapturedAudio(
        flaggedPacketProcessor, 0, flaggedPacketAudio, 512, 2, true);
    check(
        DPWIMProcessorTestAccess::captureDiscontinuities(
            flaggedPacketProcessor, 0) == 1,
        "a flagged packet increments the capture diagnostic");
    flaggedAudio.clear();
    flaggedPacketProcessor.processBlock(flaggedAudio, midi);
    check(
        flaggedAudio.getMagnitude(
            0, 0, flaggedAudio.getNumSamples()) > 0.7f,
        "a flagged packet preserves queued capture continuity");
    flaggedPacketProcessor.releaseResources();

    DPWIMProcessorTestAccess::writeCapturedAudio(
        observedBlockProcessor, 0, capturedAudio, 4096, 2);
    juce::AudioBuffer<float> primedSourceAudio(2, 256);
    primedSourceAudio.clear();
    observedBlockProcessor.processBlock(primedSourceAudio, midi);
    check(
        primedSourceAudio.getMagnitude(
            0, 0, primedSourceAudio.getNumSamples()) > 0.9f,
        "the source FIFO is primed before the oversized callback");
    DPWIMProcessorTestAccess::writeCapturedAudio(
        observedBlockProcessor, 0, capturedAudio, 4096, 2);
    juce::AudioBuffer<float> largerAudio(2, 1024);
    largerAudio.clear();
    std::thread largerCallback([&] {
        observedBlockProcessor.processBlock(largerAudio, midi);
    });
    largerCallback.join();
    check(largerAudio.getMagnitude(
              0, 0, largerAudio.getNumSamples()) < 1.0e-6f,
          "the first oversized callback mutes a fully primed source");
    check(
        observedBlockProcessor.getLatencySamples()
            == captureStabilityLatency,
          "the audio thread only publishes a pending block observation");
    constexpr int observedBlockLatency = 1027;
    check(waitForLatency(
              observedBlockProcessor, observedBlockLatency, 50),
           "the message timer commits the observed block and host latency");
    check(
        DPWIMProcessorTestAccess::committedBlockSafetyFrames(
            observedBlockProcessor)
                == preparedBlockSafetyFrames
            && DPWIMProcessorTestAccess::pendingBlockSafetyFrames(
                   observedBlockProcessor)
                == observedBlockLatency,
        "host PDC is notified before the audio-thread safety commit");
    check(
        DPWIMProcessorTestAccess::
            hostNotificationPrecedesSafetyPublication(),
        "the shared commit helper orders host PDC before audio safety");
    setPlainValue(
        observedBlockProcessor, "dryEnabled", 1.0f);
    largerAudio.clear();
    observedBlockProcessor.processBlock(largerAudio, midi);
    check(
        DPWIMProcessorTestAccess::committedBlockSafetyFrames(
            observedBlockProcessor)
                == observedBlockLatency
            && DPWIMProcessorTestAccess::pendingBlockSafetyFrames(
                   observedBlockProcessor)
                == 0,
        "the next callback atomically adopts the host-notified safety");
    largerAudio.clear();
    largerAudio.setSample(0, 0, 0.5f);
    largerAudio.setSample(1, 0, 0.5f);
    observedBlockProcessor.processBlock(largerAudio, midi);
    check(largerAudio.getMagnitude(
              0, 0, largerAudio.getNumSamples()) < 1.0e-6f,
          "committed oversized-block Dry delay spans the next callback");
    largerAudio.clear();
    observedBlockProcessor.processBlock(largerAudio, midi);
    check(std::abs(largerAudio.getSample(0, 3) - 0.5f) < 0.001f,
          "committed Dry delay matches the 1027-sample host latency");
    observedBlockProcessor.releaseResources();

    DPWIMAudioProcessor oversizedBlockProcessor;
    oversizedBlockProcessor.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application,
        0, {});
    oversizedBlockProcessor.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> oversizedAudio(2, 16384);
    oversizedAudio.clear();
    oversizedAudio.setSample(0, 0, 0.5f);
    oversizedAudio.setSample(1, 0, 0.5f);
    oversizedBlockProcessor.processBlock(oversizedAudio, midi);
    check(
        oversizedBlockProcessor.getLatencySamples()
            == captureStabilityLatency,
        "callbacks beyond reserve leave current PDC stable until commit");
    constexpr int boundedRealtimeLatency = 8209;
    check(waitForLatency(
              oversizedBlockProcessor,
              boundedRealtimeLatency, 50),
          "reserve-bounded latency commits on the message timer");
    oversizedAudio.clear();
    oversizedBlockProcessor.processBlock(oversizedAudio, midi);
    oversizedAudio.clear();
    oversizedAudio.setSample(0, 0, 0.5f);
    oversizedAudio.setSample(1, 0, 0.5f);
    oversizedBlockProcessor.processBlock(oversizedAudio, midi);
    check(
        oversizedBlockProcessor.getLatencySamples()
            == boundedRealtimeLatency,
        "callbacks beyond the realtime reserve use its bounded latency floor");
    int oversizedImpulseFrame = -1;
    for (int frame = 0; frame < oversizedAudio.getNumSamples(); ++frame)
        if (oversizedImpulseFrame < 0
            && std::abs(oversizedAudio.getSample(0, frame)) > 0.4f)
            oversizedImpulseFrame = frame;
    check(
        oversizedImpulseFrame == boundedRealtimeLatency,
        "bounded oversized-block Dry delay matches host latency");
    oversizedBlockProcessor.releaseResources();

    // Keep the original -200 ms low-rate case alongside -500 ms.
    for (const float extraOffset : {0.0f, -300.0f}) {
        DPWIMAudioProcessor lowRateProcessor;
        lowRateProcessor.setSource(
            0, DPWIMAudioProcessor::SourceMode::Application,
            0, {});
        setPlainValue(lowRateProcessor, "targetLatency", 250.0f);
        setPlainValue(lowRateProcessor, "sourceOffset0", -200.0f);
        setPlainValue(lowRateProcessor, "sourceOffsetExtra0", extraOffset);
        setPlainValue(lowRateProcessor, "sourceTranspose0", 1.0f);
        lowRateProcessor.prepareToPlay(16000.0, 512);
        const int lowRateMaximumLatency = extraOffset == 0.0f ? 8736 : 13536;
        check(
            lowRateProcessor.getLatencySamples()
                == lowRateMaximumLatency,
            "low-rate maximum timeline reports the full latency");
        int lowRateImpulseFrame = -1;
        for (int block = 0;
             block <= lowRateMaximumLatency / audio.getNumSamples() + 1;
             ++block) {
            audio.clear();
            if (block == 0) {
                audio.setSample(0, 0, 0.5f);
                audio.setSample(1, 0, 0.5f);
            }
            lowRateProcessor.processBlock(audio, midi);
            for (int frame = 0; frame < audio.getNumSamples(); ++frame)
                if (lowRateImpulseFrame < 0
                    && std::abs(audio.getSample(0, frame)) > 0.4f)
                    lowRateImpulseFrame =
                        block * audio.getNumSamples() + frame;
        }
        check(
            lowRateImpulseFrame == lowRateMaximumLatency,
            "low-rate maximum dry delay matches the reported latency");
        lowRateProcessor.releaseResources();
    }

    DPWIMAudioProcessor bypassProcessor;
    setPlainValue(bypassProcessor, "dryEnabled", 0.0f);
    setPlainValue(bypassProcessor, "dryGain", -60.0f);
    setPlainValue(bypassProcessor, "bypass", 1.0f);
    bypassProcessor.prepareToPlay(48000.0, 512);
    check(bypassProcessor.getLatencySamples() == 0,
          "internal DPWIM bypass reports zero output latency");
    const auto bypassLatency = bypassProcessor.latencySnapshot();
    check(bypassLatency.effectiveMs == 0.0
              && bypassLatency.syncAdditionMs == 0.0
              && bypassLatency.samples == 0,
          "internal bypass exposes zero OUT and SYNC latency");
    int bypassImpulseFrame = -1;
    float bypassImpulseValue = 0.0f;
    for (int block = 0; block < 3; ++block) {
        audio.clear();
        if (block == 0) {
            audio.setSample(0, 0, 0.5f);
            audio.setSample(1, 0, 0.5f);
        }
        bypassProcessor.processBlock(audio, midi);
        for (int frame = 0; frame < audio.getNumSamples(); ++frame) {
            if (bypassImpulseFrame < 0
                && std::abs(audio.getSample(0, frame)) > 0.4f) {
                bypassImpulseFrame = block * 512 + frame;
                bypassImpulseValue = audio.getSample(0, frame);
            }
        }
    }
    check(bypassImpulseFrame == 0,
          "bypass passes the raw host input immediately");
    check(std::abs(bypassImpulseValue - 0.5f) < 0.001f,
          "bypass ignores Dry Input enable and gain processing");
    const auto bypassLevels = bypassProcessor.levelSnapshot();
    check(bypassLevels.dry[0] > 0.45f
              && bypassLevels.dry[1] > 0.45f,
          "bypass meter follows the immediate raw host input");
    check(bypassLevels.mainOutput[0] > 0.45f
              && bypassLevels.mainOutput[1] > 0.45f,
          "main output meter follows immediate bypass output");
    check(bypassLevels.sources[0][0] == 0.0f
              && bypassLevels.sources[0][1] == 0.0f,
          "source meters remain silent during global bypass");

    setPlainValue(bypassProcessor, "bypass", 0.0f);
    check(waitForLatency(bypassProcessor, 480, 50),
          "leaving internal bypass restores latency without timer polling");
    setPlainValue(bypassProcessor, "targetLatency", 20.0f);
    check(waitForLatency(bypassProcessor, 960, 50),
          "Base Latency changes update host latency without timer polling");
    setPlainValue(bypassProcessor, "targetLatency", 10.0f);
    check(waitForLatency(bypassProcessor, 480, 50),
          "Base Latency restores without timer polling");

    int externalBypassImpulseFrame = -1;
    for (int block = 0; block < 2; ++block) {
        audio.clear();
        if (block == 0) {
            audio.setSample(0, 0, 0.5f);
            audio.setSample(1, 0, 0.5f);
        }
        bypassProcessor.processBlockBypassed(audio, midi);
        for (int frame = 0; frame < audio.getNumSamples(); ++frame)
            if (externalBypassImpulseFrame < 0
                && std::abs(audio.getSample(0, frame)) > 0.4f)
                externalBypassImpulseFrame = block * 512 + frame;
    }
    dispatchMessagesFor(120);
    check(bypassProcessor.getLatencySamples() == 480,
          "external host bypass keeps the latency report stable");
    check(externalBypassImpulseFrame == 480,
          "host-driven bypass audio matches the reported latency");

    bypassProcessor.releaseResources();
    bypassProcessor.prepareToPlay(48000.0, 512);
    for (int block = 0; block < 2; ++block) {
        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            for (int frame = 0; frame < audio.getNumSamples(); ++frame)
                audio.setSample(channel, frame, 0.25f);
        bypassProcessor.processBlock(audio, midi);
    }
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int frame = 0; frame < audio.getNumSamples(); ++frame)
            audio.setSample(channel, frame, 0.25f);
    bypassProcessor.processBlockBypassed(audio, midi);
    check(
        audio.getMagnitude(0, 0, audio.getNumSamples()) > 0.24f
            && std::abs(audio.getSample(0, 0) - 0.25f) < 0.001f,
        "host bypass transition keeps the delayed dry stream continuous");

    audio.clear();
    bypassProcessor.processBlock(audio, midi);
    dispatchMessagesFor(120);
    check(bypassProcessor.getLatencySamples() == 480,
          "external host bypass release needs no PDC recovery");
    bypassProcessor.releaseResources();

    DPWIMAudioProcessor bypassTransitionProcessor;
    bypassTransitionProcessor.prepareToPlay(48000.0, 512);
    audio.clear();
    audio.setSample(0, 100, 0.5f);
    audio.setSample(1, 100, 0.5f);
    bypassTransitionProcessor.processBlock(audio, midi);
    setPlainValue(bypassTransitionProcessor, "bypass", 1.0f);
    audio.clear();
    bypassTransitionProcessor.processBlock(audio, midi);
    setPlainValue(bypassTransitionProcessor, "bypass", 0.0f);
    audio.clear();
    bypassTransitionProcessor.processBlock(audio, midi);
    check(audio.getMagnitude(0, 0, audio.getNumSamples()) < 1.0e-6f,
          "internal bypass release does not replay pre-bypass dry audio");

    bypassTransitionProcessor.releaseResources();
    bypassTransitionProcessor.prepareToPlay(48000.0, 512);
    audio.clear();
    audio.setSample(0, 100, 0.5f);
    audio.setSample(1, 100, 0.5f);
    bypassTransitionProcessor.processBlock(audio, midi);
    juce::Thread::sleep(60);
    audio.clear();
    bypassTransitionProcessor.processBlock(audio, midi);
    check(audio.getMagnitude(0, 0, audio.getNumSamples()) < 1.0e-6f,
          "callback discontinuity does not replay stale dry audio");
    bypassTransitionProcessor.releaseResources();

    setPlainValue(source, "targetLatency", 50.0f);
    setPlainValue(source, "dryEnabled", 0.0f);
    setPlainValue(source, "bypass", 1.0f);
    setPlainValue(source, "sourceGain1", -6.0f);
    setPlainValue(source, "sourceMute1", 1.0f);
    setPlainValue(source, "sourceTranspose1", 7.0f);
    setPlainValue(source, "sourceFinePitch1", -25.0f);
    const auto disabled = source.sourceSnapshot(1);
    check(disabled.mode == DPWIMAudioProcessor::SourceMode::Application,
          "disabling preserves source mode");
    check(disabled.executable == "example.exe",
          "disabling preserves executable identity");
    check(!disabled.enabled, "source is disabled");

    juce::MemoryBlock state;
    source.getStateInformation(state);
    DPWIMAudioProcessor restored;
    restored.setStateInformation(
        state.getData(), static_cast<int>(state.getSize()));
    const auto restoredSnapshot = restored.sourceSnapshot(1);
    check(
        restoredSnapshot.mode
            == DPWIMAudioProcessor::SourceMode::Application,
        "source mode round-trips");
    check(restoredSnapshot.executable == "example.exe",
          "source executable round-trips");
    check(!restoredSnapshot.enabled,
          "disabled state round-trips");
    checkValue(restored, "targetLatency", 50.0f);
    checkValue(restored, "dryEnabled", 0.0f);
    checkValue(restored, "bypass", 1.0f);
    checkValue(restored, "sourceGain1", -6.0f);
    checkValue(restored, "sourceMute1", 1.0f);
    checkValue(restored, "sourceMute0", 0.0f);
    checkValue(restored, "sourceTranspose1", 7.0f);
    checkValue(restored, "sourceFinePitch1", -25.0f);

    auto legacyTree = source.parameters().copyState();
    for (int i = legacyTree.getNumChildren(); --i >= 0;) {
        const auto id = legacyTree.getChild(i).getProperty("id").toString();
        if (id.startsWith("sourceBoost") || id.startsWith("sourceOffsetExtra")
            || id.startsWith("sourceMute"))
            legacyTree.removeChild(i, nullptr);
    }
    if (const auto bypassState =
            legacyTree.getChildWithProperty("id", "bypass");
        bypassState.isValid())
        legacyTree.removeChild(bypassState, nullptr);
    juce::MemoryBlock legacyState;
    if (auto legacyXml = legacyTree.createXml())
        juce::AudioProcessor::copyXmlToBinary(
            *legacyXml, legacyState);
    DPWIMAudioProcessor legacyRestored;
    setPlainValue(legacyRestored, "bypass", 1.0f);
    setPlainValue(legacyRestored, "sourceBoost1", 12.0f);
    setPlainValue(legacyRestored, "sourceMute1", 1.0f);
    setPlainValue(legacyRestored, "sourceOffsetExtra1", -300.0f);
    legacyRestored.setStateInformation(
        legacyState.getData(),
        static_cast<int>(legacyState.getSize()));
    checkValue(legacyRestored, "bypass", 0.0f);
    checkValue(legacyRestored, "sourceGain1", -6.0f);
    checkValue(legacyRestored, "sourceOffset1", -25.0f);
    checkValue(legacyRestored, "sourceBoost1", 0.0f);
    checkValue(legacyRestored, "sourceMute1", 0.0f);
    checkValue(legacyRestored, "sourceOffsetExtra1", 0.0f);

    restored.setSourceEnabled(1, true);
    check(restored.sourceSnapshot(1).enabled,
          "source can be re-enabled without reselection");

    DPWIMAudioProcessor pitchTimeline;
    pitchTimeline.setSource(
        0, DPWIMAudioProcessor::SourceMode::Application, 0, {});
    setPlainValue(pitchTimeline, "sourceTranspose0", 12.0f);
    pitchTimeline.prepareToPlay(48000.0, 512);
    const auto pitchLatency = pitchTimeline.latencySnapshot();
    check(std::abs(pitchLatency.effectiveMs - 52.0) < 0.01,
          "capture safety and pitch processing share one effective latency");
    check(pitchLatency.samples == 2496,
          "capture-stable pitch latency is included in host reporting");
    pitchTimeline.releaseResources();

    checkExtendedSourceControls();
    checkSourceMute();
    checkPitchShifter();

    if (failures == 0) {
        std::cout << "DPWIM processor state tests passed\n";
        return 0;
    }
    std::cerr << failures << " processor state test(s) failed\n";
    return 1;
}
