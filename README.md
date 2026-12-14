# DirectPipe Windows Input Mixer (DPWIM)

> Mix and synchronize your DAW input with Windows application audio in one
> plugin.
>
> 하나의 플러그인에서 DAW 입력과 Windows 애플리케이션 오디오를 믹스하고
> 동기화하세요.

## DirectPipe 

**[DirectPipe](https://github.com/LiveTrack-X/DirectPipe)** is a cross-platform
real-time VST2/VST3/AU host with plugin-chain processing, fast preset switching,
and external control through hotkeys, MIDI, Stream Deck, WebSocket, and HTTP.

**[DirectPipe](https://github.com/LiveTrack-X/DirectPipe)**는 VST2/VST3/AU
플러그인 체인, 빠른 프리셋 전환, 단축키·MIDI·Stream Deck·WebSocket·HTTP
제어를 지원하는 실시간 오디오 플러그인 호스트입니다.

DPWIM can be loaded by DirectPipe as a regular 64-bit VST2/VST3 effect, but it
does not require DirectPipe and can run independently in another compatible
DAW.

DPWIM은 DirectPipe에서 일반 64-bit VST2/VST3 플러그인으로 사용할 수 있지만,
DirectPipe가 필수는 아니며 다른 호환 DAW에서도 독립적으로 사용할 수
있습니다.

## About DPWIM / DPWIM 소개

**DirectPipe Windows Input Mixer (DPWIM)** is a standalone Windows x64
VST2/VST3 audio-effect plugin that preserves the existing microphone or plugin
chain input and mixes in audio captured from Windows applications or the
desktop.

It provides independent gain, mute, ON/OFF, and synchronization controls for
up to four sources without requiring a virtual audio device. DPWIM is currently
a free GPL-3.0 public preview.

**DirectPipe Windows Input Mixer(DPWIM)**는 기존 마이크·플러그인 체인 입력을
유지하면서 Windows 애플리케이션 또는 데스크톱 오디오를 직접 합성하는
Windows x64 VST2/VST3 플러그인입니다.

최대 4개 소스의 음량, 음소거, ON/OFF, 싱크를 각각 조절할 수 있으며 별도의
가상 오디오 장치 없이 사용할 수 있습니다. 현재 GPL-3.0 기반의 무료 공개
프리뷰입니다.

**[Download DPWIM v0.3.5 / DPWIM v0.3.5 다운로드](https://github.com/LiveTrack-X/DPWIM/releases/tag/v0.3.5)**

Status: `v0.3.5` is an unsigned Windows x64 public preview. It is locally
software-verified, but not broadly DAW-matrix-tested or claimed
production-ready.

상태: `v0.3.5`는 Windows x64 공개 프리뷰입니다. 로컬 소프트웨어 검증은
통과했지만 코드 서명과 광범위한 DAW 호환성 검증은 아직 완료되지 않았으며,
프로덕션 준비 완료를 주장하지 않습니다.

### What's new in v0.3.5 / v0.3.5 주요 변경 사항

- Raise quiet apps up to **+24 dB** and adjust sync by **±500 ms**.
- Use **M** to mute a source without stopping capture. Enabled apps reconnect
  after restart, even with the editor closed.

- 앱별 Gain을 **+24 dB**, Sync Offset을 **±500 ms**까지 조절할 수 있습니다.
- **M**으로 캡처를 유지하며 음소거하세요. 플러그인 창을 닫아도 켜 둔 앱이
  다시 실행되면 자동으로 연결합니다.

[Full release notes / 전체 릴리즈 노트](https://github.com/LiveTrack-X/DPWIM/releases/tag/v0.3.5)

## Signal flow

```text
Host input -> common dry delay ----------------------+
App/Desktop -> process loopback -> FIFO/sync -> pitch +-> mixed output
```

The plugin has no runtime dependency on DirectPipe. DirectPipe can load it as a
normal 64-bit VST2/VST3 effect.

![DPWIM v0.3.5 — example sources showing Mute, Waiting and OFF](https://raw.githubusercontent.com/LiveTrack-X/DPWIM/v0.3.5/docs/images/dpwim-mixer-console.png)

## Source controls / 소스별 조절

Each Gain dial reaches **+24 dB** and each
Sync Offset dial reaches **±500 ms**. Type a value under the dial for precise
adjustments. Double-click the dial to reset it to zero. Watch MAIN OUT for
clipping when boosting quiet apps.

앱별 Gain을 **+24 dB**까지, Sync Offset을
**±500 ms**까지 조절할 수 있습니다. 노브 아래에 숫자를 직접 입력할 수
있고 노브를 더블클릭하면 0으로 돌아갑니다. 작은 소리를 키울 때는
MAIN OUT의 클리핑 표시를 확인하세요.

Existing DAW automation keeps its original scale. The plugin writes the
portion above +12 dB to `Boost` and the portion beyond ±200 ms to
`Extra Offset`. Both default to zero when loading older presets.

기존 DAW 자동화 범위는 그대로입니다. 플러그인은 +12 dB를 넘는 게인을
`Boost`에, ±200 ms를 넘는 보정분을 `Extra Offset`에 기록합니다.
이전 프리셋을 불러오면 두 값은 0으로 초기화됩니다.

**Mute and automatic reconnect (v0.3.5).** Each source's **M** button fades
its contribution out or in over 5 ms. Capture, pitch, sync and reported delay
stay active, even while muted. **OFF** stops capture and reconnection. With
the editor closed, enabled apps still reconnect after restart. **Waiting**
means the saved executable path cannot be matched to exactly one running
app. If the app moved or several copies are open, use **Refresh apps** and
choose the desired process. Older name-only presets require a unique match;
mute defaults to off. New presets include the selected executable path.
Matching is by executable, not window or profile. Another instance at
the same path can become the only match after the selected one exits.

**음소거와 자동 재연결(v0.3.5).** 소스의 **M** 버튼은 5ms에 걸쳐
소리만 끄거나 켭니다. 캡처, 피치, 싱크와 호스트에 보고하는 지연은
유지합니다. **OFF**는 캡처와 자동 재연결을 모두 중단합니다.
플러그인 창을 닫아도 켜 둔 앱을 다시 실행하면 자동으로 연결됩니다.
실행 파일 경로와 일치하는 앱이 없거나 여러 개면 **Waiting** 상태로
기다립니다. 설치 경로가 달라졌거나 같은 앱이 여러 개면 **Refresh apps**를
누르고 원하는 프로세스를 선택하세요. 이전 프리셋은 이름이 일치하는 앱이
하나일 때만 연결하며, 음소거는 해제 상태입니다. 새 프리셋에는 선택한
앱의 실행 파일 경로가 포함됩니다.
창이나 프로필이 아닌 실행 파일을 기준으로 연결하므로, 선택한 앱을 닫았을 때
같은 경로의 다른 인스턴스가 하나만 남으면 그쪽으로 연결될 수 있습니다.

## Current controls

- Base Latency: the user-selected 10-250 ms floor for stable capture and input
  alignment. While any capture source is active, DPWIM automatically uses at
  least 20 ms and raises it further when host-block or source processing safety
  needs more time.
- Dry Input ON/OFF: mute the upstream/microphone path without stopping app capture.
- Dry Gain: independent level for the upstream/microphone path.
- Four source slots: one selected application or desktop capture.
- Per-source ON/OFF: suspend capture and mixing without losing the selection.
- Per-source Mute: silence a source while keeping capture and timing active.
- Per-source Gain: independent -60 to +24 dB adjustment in 0.1 dB steps.
- Per-source Offset: signed -500 to +500 ms manual sync trim in 0.1 ms steps.
- Automatic common-timeline rebase: a negative source offset delays the other
  active paths by only the amount needed to keep that source causal.
- OUT latency indicator: shows effective output latency, added sync latency,
  and the sample count reported to the host. It is DPWIM's own delay, not a
  measurement of end-to-end host or device latency.
- Per-source Advanced: Transpose (-12 to +12 semitones) and Fine Pitch
  (-100 to +100 cents).
- Global BYPASS inside DPWIM: immediately passes the raw host input at unity,
  excludes all captured sources and DPWIM processing, and reports zero DPWIM
  latency.
- Host/DAW bypass: remains a separate standard bypass path. It passes raw
  input at the unchanged OUT delay when the host invokes plugin bypass
  processing, so the audio position and PDC report stay consistent. A host
  that removes the plugin node entirely may provide its own immediate bypass.
- Horizontal L/R meters: show each Dry/source contribution after its gain and
  source processing, with a left-to-right dBFS scale, peak hold, and clip
  indication. Meter animation refreshes at 60 Hz. In BYPASS, only the immediate
  raw Dry Input is metered.
- Vertical MAIN OUT meter: shows the final summed stereo output at the far
  right. During BYPASS it follows the raw host input that is passed through.
- Footer status: `Created by LiveTrack` links to the DPWIM repository. When a
  newer GitHub release exists, the full orange
  `Update available | Created by LiveTrack` link opens that release.
- Refresh: updates the selectable Windows process list.

New instances start at the minimum 10 ms Base Latency with Dry Gain and all
source gains at 0 dB. Saved host projects and presets restore their own values.

The meters are informational only: they are not DAW parameters and are not
stored in projects or presets. Mono host input is mirrored across the L/R meter
display.

레벨미터는 정보 표시 전용이며 DAW 파라미터나 프로젝트·프리셋 저장값이
아닙니다. 모노 호스트 입력은 L/R 미터에 동일하게 표시됩니다. Dry와 각
소스의 실제 믹스 기여도를 게인·소스 처리 이후 지점에서 확인할 수 있으며,
바이패스 중에는 즉시 통과하는 원본 Dry Input만 표시합니다.

오른쪽 끝의 세로 MAIN OUT 미터는 모든 경로를 합산한 최종 출력을
표시합니다. 따라서 개별 소스에는 없던 합산 클리핑도 확인할 수 있으며,
바이패스 중에는 실제로 즉시 통과하는 원본 입력을 표시합니다.

`OUT Latency = Base Latency + automatic SYNC addition`. SYNC includes any
active-source host-block safety above Base, negative-offset rebasing, and pitch
processing latency; positive offsets delay only their source. At 48 kHz a new
instance with no active source remains 480 samples. With an active source,
the ordinary minimum is 960 samples / 20 ms.

OUT은 DPWIM이 추가하고 호스트에 보고하는 지연입니다. DirectPipe나 DAW가
표시하는 전체 지연에는 장치 버퍼, 다른 플러그인, 호스트 처리 시간이 더해질
수 있으며 실제 출력-입력 왕복을 측정한 값은 아닙니다. DPWIM 내부 BYPASS는
DPWIM 지연을 0으로 만들지만, 호스트 자체의 체인 바이패스는 별도 경로로
동작합니다. 호스트가 플러그인의 바이패스 처리를 호출하는 동안에는 원음을
기존 OUT 지연에 맞춰 출력하므로 실제 오디오 위치와 PDC 보고가 일치합니다.
호스트가 플러그인 노드를 체인에서 완전히 분리하는 방식이라면 호스트 자체의
즉시 바이패스 동작을 따릅니다.

Each captured source has its own bounded FIFO and drift-correction clock. App
mode includes the selected process tree; desktop mode captures system output
while excluding the current host process tree to reduce feedback.

Prepared active-source callbacks up to 8192 frames are covered without
audio-thread allocation. If a host unexpectedly supplies a larger block, DPWIM
keeps Dry audio running but mutes/re-primes captured sources rather than mixing
a partial block. A larger-than-prepared supported block is observed with an
atomic only; the 60 Hz message-thread timer notifies the host PDC first, and
the next audio callback then adopts the common floor. A discard generation
seen anywhere during FIFO rendering invalidates that complete source block.

Pitch processing adds algorithmic latency; the common timeline and the
OUT/host latency report include it automatically.

피치 처리는 알고리즘 지연을 추가하며, 공통 타임라인과 OUT/호스트 지연
보고에 자동 반영됩니다.

Speed, Tempo, and Loop processing are not part of the current scope.

Speed, Tempo, Loop 처리는 현재 범위에 포함되지 않습니다.

The editor performs one short HTTPS request to GitHub's public latest-release
endpoint once when opened. It sends no project, audio, or user data. Offline or
failed checks stay silent. DPWIM does not download or replace plugin files
automatically.

에디터를 열면 GitHub의 공개 최신 릴리즈 주소를 HTTPS로 한 번 확인합니다.
프로젝트·오디오·사용자 데이터는 전송하지 않으며, 오프라인이거나 확인에
실패하면 별도 경고를 표시하지 않습니다. 플러그인 파일을 자동 다운로드하거나
교체하지는 않습니다.

## Requirements

- Windows 10 build 20348 or later
- Visual Studio 2022 C++ toolchain
- CMake 3.22+
- Network access for the pinned JUCE fetch, or a local JUCE source override
- Optional valid VST2 SDK headers for the VST2 target

## Build

```powershell
cmake -S . -B build -DDPWIM_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

To enable VST2 without copying its SDK into the repository:

```powershell
cmake -S . -B build `
  -DDPWIM_VST2_SDK_PATH=C:/path/to/VST2_SDK `
  -DDPWIM_BUILD_TESTS=ON
```

VST2 headers are not redistributed. DPWIM source and release binaries are
licensed under GPL-3.0-only; see `LICENSE`. Release binaries are currently
unsigned.

## Local verification

Run the Windows checks with both plugin formats enabled:

```powershell
ctest --test-dir build -C Release --output-on-failure
.\build\Release\dpwim-reconnect-smoke.exe
.\build\Release\dpwim-plugin-probe.exe `
  '.\build\DPWIM_artefacts\Release\VST3\DirectPipe Windows Input Mixer.vst3' `
  '.\build\DPWIM_artefacts\Release\VST\DirectPipe Windows Input Mixer.dll'
```

The reconnect test starts and restarts a silent helper, checks that Mute and
latency survive reconnection, and checks ambiguous and disabled sources.
The optional `dpwim-loopback-smoke.exe` plays an audible test tone in its own
process and verifies captured frames and non-zero energy.
The host probe scans and instantiates both formats,
checks the dry impulse against reported latency, and round-trips plugin state.

Manual validation in DirectPipe and representative third-party DAWs is still
required before a stable/general-compatibility claim.

## AI-assisted development / AI 보조 개발

DPWIM is developed with substantial assistance from AI coding tools, primarily
Codex. The initial ideas, product direction, and basic structure of selected
documents are owner-led; scope, priorities, and final acceptance decisions
remain owner-led as well.

DPWIM uses the
[SDAD Protocol](https://github.com/LiveTrack-X/spec-driven-ai-development)
(SPEC-Directed AI Development), developed alongside this work, as a
repository-local development control layer. It keeps the active scope,
validation evidence, unresolved findings, and owner gates for actions such as
releases or public compatibility changes explicit. SDAD controls the
development workflow only and is not part of the DPWIM runtime.
AI-assisted output is reviewed and validated where possible, but AI use does
not itself guarantee correctness or replace owner responsibility.

DPWIM은 주로 Codex 같은 AI 코딩 도구의 상당한 보조를 받아 개발합니다.
초기 아이디어, 제품 방향, 일부 문서의 기본 구조는 소유자가 정하며,
범위·우선순위·최종 승인 결정도 소유자가 맡습니다.

이 작업과 함께 개발한
[SDAD Protocol](https://github.com/LiveTrack-X/spec-driven-ai-development)
(SPEC-Directed AI Development)을 저장소 내부의 개발 제어 계층으로
사용합니다. SDAD는 현재 범위, 검증 증거, 미해결 항목, 릴리즈나 공개 호환성
변경 같은 행동의 소유자 게이트를 명시적으로 관리합니다. SDAD는 개발
워크플로만 제어하며 DPWIM 런타임의 일부가 아닙니다. AI 보조 산출물은
가능한 범위에서 검토·검증하지만, AI 사용 자체가 정확성을 보장하거나
소유자의 책임을 대체하지는 않습니다.

## License

Copyright (c) 2026 LiveTrack-X.

DPWIM is free software licensed under the GNU General Public License version 3
only (`GPL-3.0-only`).
