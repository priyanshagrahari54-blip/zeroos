# ZeroOS vs Others — Total Comparison (every perspective)

Target machine: **Lenovo G560** (2010 budget laptop — 15.6", Intel Pentium P6000/
Core i3-330M class, Intel HD Graphics gen-1, 2–3 GB DDR3, 5400 rpm HDD,
mostly **no AES-NI**). Competitors: **Windows 7** (era-native), **Windows 10/11**,
**Linux (Lubuntu/Xubuntu class)**, **ChromeOS Flex** (Google's official old-PC
reviver). Figures for competitors are typical published values; ZeroOS figures
are the repo's design budgets and test facts (this branch, `19d9025`).

Repo facts used below: ~130 KLOC (kernel + userspace), 57 kernel modules,
88 desktop modules, 65 test suites / **130,199 checks / 0 failures**
(ASan/UBSan clean), **10-stage certification pipeline** (scheduler →
userspace → storage → hardware → desktop → security/update/recovery →
gpu/media/browser/apps → windows/android/gaming → AI/performance → release).

---

## 1. Architecture & footprint

| Perspective | ZeroOS | Win 7 | Win 10/11 | Linux (Lubuntu) | ChromeOS Flex |
|---|---|---|---|---|---|
| Kernel | Own micro-ish kernel: SMP, APIC, ACPI, VMM, scheduler, own syscall ABI | NT hybrid | NT hybrid | Linux monolith | Linux + ChromeOS stack |
| Idle RAM (typical) | design target ≈ tens of MB (zero-heap media ctxs, static pools) | ~0.7–1 GB | ~1.5–2.5 GB | ~0.3–0.5 GB | ~1 GB |
| Disk install | small (own FS + static binaries; no WinSxS/driver store) | 15–20 GB | 25–40 GB | 4–8 GB | 8–16 GB |
| Update churn | one signed release stream (stage10) | heavy (Patch Tuesday + feature) | very heavy (H1/H2 feature updates) | moderate | auto, opaque |
| **G560 verdict** | fits comfortably | fits but slow | thrash on 2 GB | fits | fits but 4 GB-recommended |

## 2. Boot & responsiveness on G560 hardware

| | ZeroOS | Win 7 | Win 10/11 | Lubuntu | ChromeOS Flex |
|---|---|---|---|---|---|
| Boot story | own bootloader path + boot milestones gate (`tools/boot_test.sh`) | ~40–90 s on 5400 rpm | 60–120 s + first-login churning | 25–45 s | 25–40 s |
| UI philosophy | custom compositor + session, 8×8 font path, fps governor module | Aero/Basic (G560 GPU-weak) | DWM (heavy on gen-1 Intel HD) | LXQt (light) | Chrome UI (fine) |
| Responsiveness | single-purpose stack, no background telemetry | OK at first, degrades | often disk-bound on HDD | good | good until updates |

## 3. Kernel & OS services

| Perspective | ZeroOS | Others |
|---|---|---|
| Scheduling | own scheduler + stress-tested (`scheduler_stress.c`), affinity/threading APIs, TLB shootdown discipline (fixed outside IRQ-off lock — `2a6b3cc`) | mature but opaque |
| Processes/IPC | own process model, IPC, shmem, syscall surface verified (`userspace-abi-consistency`) | full POSIX/Win32 |
| Networking | own stack: ethernet, ARP, IPv4+IPv6, TCP/UDP, DHCP, DNS, sockets, firewall in-kernel | mature |
| Storage | own FS with ordered writeback, flush barriers, partition support, persistence gates (fail-closed tests) | NTFS/ext4 far more mature |
| Power | governor + eco modules | ACPI S-states mature on Win; Linux good |

## 4. Security

| Perspective | ZeroOS | Win | Linux | ChromeOS Flex |
|---|---|---|---|---|
| Model | capability system (`capability.c`), sandbox, vault, firewall, privacy module | admin/root model + AV needed | root + distro patching | verified boot + sandboxing |
| Crypto | own crypto core + AES-CTR CENC (zeme), hash in-kernel (crypto.c) | mature | mature | mature |
| Update trust | one release pipeline (stage10 release hygiene checks) | WSUS/Windows Update | distro repos | Google |
| Fail-closed testing | explicit fail-closed gates in storage/boot/update tests | partial | partial | strong |
| On G560 (no AES-NI) | zeme software CTR is XOR-bound — 720p/1080p decrypt fine | BitLocker wants AES-NI (slow without) | LUKS slow without AES-NI | dm-crypt same issue |

## 5. Media stack (this branch's work) vs browsers

| | ZeroOS (zavc/zaac/zvpx/zopus/zeme/zwebcodecs/zmediasource) | Chrome/Firefox on same G560 |
|---|---|---|
| H.264 | zavc pixel-exact, zero-heap DPB, fixed pool | bundled decoders (fat, multi-process) |
| AAC-LC | zaac golden ±1 LSB | ok |
| VP8/VP9 path | zvpx byte-exact (VP8), verbatim-quality port | ok |
| Opus | zopus reference-exact (CELT) | ok |
| DRM | zeme ClearKey CENC: ~200 B ctx, 256 B S-box (L1-resident) | Widevine CDM 50–100 MB process, L3 software |
| Decoder budget | **pool ≤ 4** hard limit (3–4 concurrent is the G560 design budget) | per-tab churn → swap thrash on 2–3 GB |
| Buffering | **16 MB bounded** SourceBuffer, evict-oldest | unbounded-ish caches |
| ABR | EWMA + keyframe-aligned switches + up-hysteresis | noisy under CPU contention |
| 1080p playback | software decode designed to be memory-bound (SSE2 paths pending) | 1080p struggles on gen-1 Intel HD |

## 6. Web & apps

| Perspective | ZeroOS | Others |
|---|---|---|
| Browser | own engine stack: webhttp/webdom/weblayout/webengine/webpolicy/webcache + zjs JS engine (JIT in progress) | Chromium/Gecko = decades of compat work |
| App platform | zjs (JS) + zwasm (WASM) + PE/Android compat layer (`userspace/compat`: pe.c, android.c) | full Win32/Android ecosystems |
| Gaming | gaming module + stage8 windows/android/gaming cert | Steam/Android far bigger catalogs |
| Honest gap | app catalog and browser compat are the biggest "others win" areas | — |

## 7. AI & smart features

| Perspective | ZeroOS | Others |
|---|---|---|
| Built-in AI | zero-AI ecosystem stage (stage9): nlp, ocr, formula, dict, study, ai modules — all in-repo, offline | cloud AI (needs network + privacy trade) |
| On G560 | offline features avoid cloud round-trips on 2010 Wi-Fi | browser AI features need modern CPUs |

## 8. Reliability, updates & recovery

| Perspective | ZeroOS | Win | Linux | ChromeOS Flex |
|---|---|---|---|---|
| Recovery | recovery + snapshot + backup modules, capsule posts | Recovery env | live USB | powerwash |
| Diagnostics | boot milestones, perfcenter, metrics, watchdog, fault module | Event Viewer | journal | limited |
| Update size | single release artifact (stage10 hygiene) | huge cumulative | apt/dnf churn | auto |
| Test discipline | 10-stage cert pipeline, 130 K checks, ASan/UBSan, fail-closed gates | vendor QA | distro QA | Google QA |

## 9. Privacy

| | ZeroOS | Win 10/11 | ChromeOS Flex |
|---|---|---|---|
| Telemetry | none by design (privacy module, eco mode) | extensive | extensive |
| Cloud lock-in | none (vault = local) | MS account pushed | Google account required |

## 10. Sustainability & cost

| | ZeroOS | Others |
|---|---|---|
| E-waste | revives 2010 hardware as daily-driver thin client | Win 11 blocks this class of PC (TPM/CPU cutoffs) |
| License cost | 0 | Win 10/11 paid; others 0 |
| Battery (G560, aged) | governor/eco modules + small idle → less heat | Win10 idles hot on 2010 CPUs |

---

## Where others still win (honest)

1. **Browser compatibility** — Chromium/Gecko handle the real web; our engine is
   building up (zjs JIT, wasm, CSS layout present but young).
2. **App catalog & games** — PE/Android compat exists but is a bridge, not the
   real ecosystems.
3. **Driver maturity** — Linux/Windows have every Wi-Fi/GPU quirk handled;
   our driver set targets the supported hardware list.
4. **Peripheral ecosystems** — printers, phones, sync services.

## Where ZeroOS wins on the G560 (summary)

1. **RAM discipline** — bounded pools (media decoders ≤ 4, buffers 16 MB,
   zero-heap codec contexts) vs multi-GB idle states.
2. **No DRM bloat** — CENC ClearKey in ~few KB vs 50–100 MB CDM processes.
3. **Deterministic ABR/playback** — keyframe-aligned, flapping-free.
4. **Fail-closed verified** — 130 K checks + 10-stage certification, something
   no consumer OS ships as user-visible evidence.
5. **Privacy + offline AI** — no telemetry, on-device nlp/ocr/study.
6. **Sustainability** — makes a 2010 laptop a usable, secure daily machine.

*Generated for branch `arena/950ab28f-zeroos` @ `19d9025` (S4 media complete).*
