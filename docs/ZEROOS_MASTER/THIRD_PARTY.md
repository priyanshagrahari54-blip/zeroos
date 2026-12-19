# ZEROOS — Third-party components, licenses and provenance

Status: current. Audience: release engineering, license review.
Companion artifacts: `LICENSE`, `tools/sbom.py` (generates the SPDX-style SBOM), `docs/ZEROOS_MASTER/BUILD.md`.

## 1. Project license

ZEROOS source in this repository is released under the MIT License; the full text is in `LICENSE` at the repository root. Every tracked source file is covered by that single license — there are no per-file divergent licenses and no submodules (`.gitmodules` is absent).

## 2. Bundled third-party code: none

No third-party source is vendored, linked, or embedded in the bootable artifacts:

- The repository has no `vendor/`, `third_party/`, `external/` or `deps/` directory and no git submodules.
- The kernel is freestanding: `tools/check_release_hygiene.sh` proves `zeroos.elf` is an `EXEC` with no `DT_NEEDED` entries and no undefined libc symbols, so no system library is linked at build time.
- `tools/*.py` import only the Python standard library plus in-tree modules (`gpt`, `verify_iso`, `zjfs`).
- Bootloader: GRUB is invoked as a host tool to build the ISO image staging tree (`grub-mkrescue` in the image build); no GRUB source is vendored into the repository and GRUB is not statically linked into `zeroos.elf`.

Candidate libraries discussed in `docs/ZEROOS_MASTER/LIBRARY_REUSE_AND_INTEGRATION_PLAN.md` (LZ4, HarfBuzz, …) are **candidates only** — none are imported, so no license obligations attach to the shipped kernel or ISO today. Any future import must record its license here and in the SBOM before the code lands.

## 3. Host build and test tools

These are the only external dependencies of the build, and each is used as a host executable — never linked into ZEROOS.

| Tool | Package (Ubuntu 24.04 / CI runner) | License | Role in the build | Compatible with MIT project? |
|---|---|---|---|---|
| `gcc` (incl. `cc1`, assembler/linker driver) | `gcc` | GPL-3.0-or-later with GCC Runtime Library Exception | Compiles kernel C sources | Yes — host tool only; no runtime library is linked (freestanding, `-nostdlib`) |
| `ld`, `as`, `objcopy`, `objdump`, `nm`, `readelf`, `strings`, `size`, `strip`, `ar` | `binutils` | GPL-3.0-or-later | Assemble, link, inspect, symbol extraction | Yes — host tools only; not linked or redistributed |
| `make` | `make` | GPL-3.0-or-later | Build driver | Yes — host tool only |
| `python3` | `python3` | PSF-2.0 | Build/sign/verify/ISO scripts | Yes — host interpreter only |
| `grub-mkrescue`, `grub-mkstandalone`, `grub-file`, modules | `grub-pc-bin`, `grub-common` | GPL-3.0-or-later | Builds the BIOS/UEFI boot image staged into the ISO | Yes — host tool; GRUB is a separate program on the ISO, not linked into the kernel |
| `xorriso` | `xorriso` | GPL-3.0-or-later | ISO mastering | Yes — host tool only |
| `mtools` (`mcopy`, `mmd`) | `mtools` | GPL-3.0-or-later | FAT image staging (when used) | Yes — host tool only |
| `qemu-system-x86_64` | `qemu-system-x86` | GPL-2.0-only (QEMU), BSD-3-Clause (some device code) | Boot/reboot/poweroff tests in CI | Yes — test harness only, never shipped |
| `sha256sum`, `cmp`, `tar`, `gzip` | `coreutils`, `diffutils`, `tar`, `gzip` | GPL-3.0-or-later | Reproducibility comparison, SBOM hashing | Yes — host tool only |
| GitHub Actions: `actions/checkout@v4`, `actions/upload-artifact@v4` | CI runner | MIT | CI checkout and artifact upload | Yes — CI-only |

### Compatibility verdict

No GPL-licensed code is linked into, embedded in, or redistributed inside `zeroos.elf` or the release ISO, so the MIT project license is compatible: GPL obligations attach only to the host tools themselves, which are installed on the runner and are not part of the release artifacts. That claim is machine-checked:

- `tools/check_release_hygiene.sh` asserts `zeroos.elf` is `Type: EXEC`, has no dynamic section, and has no undefined libc symbols.
- `tools/release_symbols.py` cross-checks the release ELF symbols against `zeroos.map`.
- `tools/sbom.py` records the SHA-256 of every tracked source file plus the host tool versions used, so the provenance of a built artifact can be re-derived.

## 4. Dependency provenance and hashes

- CI pins the runner image to `ubuntu-24.04` (enforced by `tools/test_ci_runner_image.py`); the tool set is installed from the distro packages listed above, so versions come from the pinned runner image, not from floating downloads.
- Every build step uses in-tree sources only: `tools/sbom.py` hashes all tracked files under `kernel/`, `grub/`, `tools/` and the top-level build files and writes them into the SBOM, and the build is verified to succeed with the network disabled (`make network-offline-check`, using a network namespace with only loopback available).
- The SBOM is deterministic (sorted keys, no timestamps) so two builds of the same revision produce the same digest; a non-deterministic report such as the timestamped Stage-10 certification report under `build/` is deliberately excluded from the hashed set.
