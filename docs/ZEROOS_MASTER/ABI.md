# ZEROOS Syscall ABI Compatibility Contract (Section F)

This is the normative contract for the Ring-3 ⇄ kernel syscall ABI. It closes
Section F of `ZEROOS_REMAINING_GAP_CLOSURE.md` and is enforced by
`kernel/abi_policy.h/.c`, the `_Static_assert` layout block at the top of
`kernel/syscall.c`, `userspace/tests/abi_consistency.py`, and
`tests/abi_policy_test.c` (`make abi-policy-test`).

The public surface is `userspace/include/zeroos/syscall.h`; the kernel mirror
is `kernel/syscall.h` (plus `kernel/ipc.h`, `kernel/input_core.h`,
`kernel/mouse_core.h` for the enums it mirrors).

## 1. Versioning

`ZEROOS_SYSCALL_ABI_VERSION` is a single 32-bit word:

```
major = version >> 16        ZEROOS_SYSCALL_ABI_VERSION_MAJOR  (currently 1)
minor = version & 0xffff     ZEROOS_SYSCALL_ABI_VERSION_MINOR  (currently 5)
```

- A **major** bump is a breaking change: a removed/renamed syscall, a changed
  argument register, a structure layout change, or a flag bit redefined.
- A **minor** bump is strictly additive: a new feature bit in
  `struct zeroos_abi_info.features`, or a new field appended to a structure.
  Every older caller stays valid.
- The handshake is `ZEROOS_SYS_ABI_INFO` with `rdi = &info`,
  `rsi = sizeof(buffer)`. The kernel fills `version`, `size` (the kernel's
  structure size), `features`, and `max_transfer`. `abi_handshake_check()`
  accepts a caller with the **same major** and **any minor**, and rejects a
  caller buffer smaller than the kernel structure (`-EFAULT` at the syscall).
  `userspace/runtime.c:runtime_ready()` compares the major field only.
- The kernel buffer write uses `abi_copy_size(capacity, sizeof(info))`: it
  never writes past `min(capacity, sizeof)`, and a smaller-than-structure
  buffer is refused outright rather than partially filled.

## 2. Endianness

The syscall ABI is **little-endian only** (`ZEROOS_ABI_LITTLE_ENDIAN 1`).
Every field is a fixed-width little-endian scalar; no structure carries a
host-endian field. `kernel/syscall.c` asserts the compile-time byte order is
not big-endian, and `abi_host_is_little_endian()` is part of the boot
self-test. IPv4 addresses in `zeroos_socket_receive_info` are host integers
holding network-order bytes (documented at the struct).

## 3. Fixed-width integers

Only `uint8_t`, `int8_t`, `uint16_t`, `int16_t`, `uint32_t`, `int32_t`,
`uint64_t`, `int64_t` appear in public ABI structures and wrapper signatures.
`int`, `long`, `size_t`, `unsigned long`, `bool`, and enums are **not** used
as struct fields (enums are used only as syscall/flag constants with explicit
values). Argument registers carry `uint64_t`; wrappers cast narrower types
before the `int $0x80` call.

## 4. Alignment and padding

Every structure is laid out with natural alignment and **no implicit padding
holes**. Where the natural layout left a hole it is now an explicit
`uint32_t reserved;` field that producers zero:

| Structure | Size | Notes |
| --- | --- | --- |
| `zeroos_abi_info` | 24 | 4+4+8+8 |
| `zeroos_clock_info` | 24 | `padding` field already explicit, always 0 |
| `zeroos_socket_receive_info` | 8 | 4+2+2 |
| `zeroos_display_info` | 40 | 8+8+4×6 |
| `zeroos_stat` | 72 | `struct vfs_stat` twin (`_Static_assert` in fsyscall.c) |
| `zeroos_statfs` | 48 | `struct vfs_statfs` twin |
| `zeroos_dirent` | 272 | 8+4+4+`char name[256]` |
| `zeroos_input_event` | 32 | `reserved` at offset 28 (was implicit tail pad) |
| `zeroos_pci_device_info` | 112 | `reserved` at offset 12 (was implicit hole before `bar_base`) |
| `zeroos_session_info` | 40 | 8×3+4×4 |
| `zeroos_ipc_pair` | 16 | two handles |
| `zeroos_ipc_sender_info` | 32 | 8+8+4+4+8 (Section K peer identity) |

`kernel/syscall.c` holds `_Static_assert`s for every size and for both
`reserved` offsets; `tests/abi_policy_test.c` re-checks them on the host
against the same public header Ring 3 compiles against, and checks that the
sum of declared member sizes equals each struct size (so no hole can return
without a test failing). `userspace/tests/abi_consistency.py` also gates the
struct bodies byte-for-byte between `userspace/include/zeroos/syscall.h` and
`kernel/syscall.h` (and against `kernel/input_core.h`).

## 5. Reserved fields and forward compatibility

- A `reserved` field is **zero on output** and must be **zero on input**; the
  kernel never reads it and a caller never requires it. Producers zero the
  whole structure before filling (as `syscall_clock` already did and
  `vfs_readdir`/`copy_out` now do).
- **Forward compatibility:** a caller may pass an output buffer *larger* than
  the kernel structure. The kernel writes only `sizeof(structure)` bytes and
  leaves the trailing space untouched; a newer caller can therefore add
  optional trailing fields without breaking against an older kernel. A newer
  kernel may fill optional trailing fields only after bumping
  `ZEROOS_SYSCALL_ABI_VERSION_MINOR`, and a caller inspects
  `info.size`/its own capacity to learn whether a field is present
  (`abi_optional_field_present()` in `kernel/abi_policy.h` is the kernel-side
  helper).
- Structures grow only by **appending** fields.

## 6. Flags

Every syscall flag word is masked against its valid set; an **unknown
mandatory bit is `-EINVAL`**, never silently ignored. This is centralised in
`abi_flags_allowed(requested, valid)` and enforced at the syscall entry, not
only deep in a subsystem:

| Syscall | Flag word | Valid mask | Unknown bit |
| --- | --- | --- | --- |
| `WAIT` | `rdx` | `ZEROOS_WAIT_VALID_FLAGS` | `-EINVAL` (fixed: was `-EFAULT`) |
| `INPUT_WAIT` | `rsi` | `ZEROOS_WAIT_VALID_FLAGS` | `-EINVAL` (`input.c`) |
| `IPC_SEND/RECEIVE`, `PIPE_READ`, `EVENT_WAIT` | `r10` | `ZEROOS_IPC_VALID_FLAGS` | `-EINVAL` (`ipc.c`) |
| `PIPE_WRITE`, `EVENT_SIGNAL` | `r10` | `ZEROOS_IPC_FLAG_NONBLOCK` | `-EINVAL` (`ipc.c`) |
| `OPEN` | `rsi` | `VFS_O_VALID` | `-EINVAL` (`fsyscall.c`) |
| `FSYNC` | `rsi` | `ZEROOS_FSYNC_DATAONLY` | `-EINVAL` (`fsyscall.c`) |
| `MMAP` | `r10` | `ZEROOS_MMAP_PROT_WRITE` | `-EINVAL` (`fsyscall.c`) |
| `SHM_CREATE` | `rsi` | `0` (must be zero) | `-EINVAL` (`shmem.c`) |
| `SHM_MAP` | `rdx` | `ZEROOS_SHMEM_VALID_MAP_FLAGS` | `-EINVAL` (`shmem.c`) |
| `IPC_GRANT`/`SHM_GRANT` | `r10` | `*_ALL_RIGHTS` | `-EINVAL` (`syscall.c`) |
| `SESSION_OPEN` | `r8` capabilities | `ZEROOS_SESSION_CAP_ALL` | `-EINVAL` (`access.c`) |
| `POWER` | `rdi` action | `POWEROFF`/`REBOOT`/`STATUS` | `-EINVAL` (`syscall.c`) |
| `SEEK` | `rdx` whence | `SET`/`CUR`/`END` | `-EINVAL` (`vfs.c`) |
| `CLOCK` scalar selector | `r10` | `0`/`1` | `-EINVAL` (`syscall.c`) |
| `SESSION_CTL` | `rsi` action | `LOCK`/`UNLOCK`/`LOGOUT`/`DETACH`/`SWITCH` | `-EINVAL` (`access.c`) |
| `IPC_PEER_INFO` | none (syscall 66) | — | `-EINVAL` on bad handle kind, `-EBADF` wrong right/owner |
| `PROC_ACCOUNT` | none (syscall 67) | — | `-EFAULT` short/unmapped buffer, `-ENOENT` unknown pid, `-EPERM` another user's pid |

## 7. Optional fields

The ABI currently has **no optional fields**: any unknown bit or field is
refused or required. The only forward-compatible freedom is trailing buffer
space beyond `sizeof(structure)` (§5). Adding an optional field is a
deliberate change: append it, bump the minor version, and record it here.

## 8. Kernel ABI leaks of uninitialised bytes

Every structure copied to userspace is either zero-initialised before filling
or fully written field-by-field, and the two paths that copied a partially
filled object are fixed:

- `vfs_readdir()` (`kernel/storage/vfs.c`) now `memset`s the `vfs_dirent`
  before the filesystem fills ino/type/name_len/name; previously the unused
  tail of `name[256]` came from `page_alloc()` and was copied to userspace.
- `copy_out()` (`kernel/input.c`) now `memset`s the
  `zeroos_input_event` before copying, so the implicit tail padding (now the
  explicit `reserved` field) is zero.
- `syscall_clock` zeroes the whole `zeroos_clock_info`; `syscall_socket`
  writes every field of `zeroos_socket_receive_info`; `zeroos_pci_device_info`
  is zero-initialised per entry and the new `reserved` field is zero;
  `zeroos_pci_list`, `STAT`, `STATFS`, `SESSION_INFO` and `ABI_INFO` all fill
  their whole struct (`vfs_fill_stat` memsets; `access_session_info` memsets;
  `abi_info` is an aggregate initialiser).
- IOCTL-style raw copies do not exist: data transfers go through the
  validated `copy_to_user` page walker with a single buffer per call.

## 9. Syscall restart semantics

- Blocking syscalls (`WAIT`, `INPUT_WAIT`, `IPC_SEND/RECEIVE`,
  `PIPE_READ/WRITE`, `EVENT_WAIT`) return `-ZEROOS_EINTR` when the task cannot
  block (e.g. it is not in a blockable state or the wait-queue commit fails)
  or when a timed wait's `task_sleep_ticks()` returns non-zero. EINTR means
  **the syscall made no side effect**: the kernel removes the waiter from the
  wait queue and restores the task, so a retry starts from a clean state.
  `wait_queue_commit()` now unlinks the task from its wait queue and restores
  it to `TASK_RUNNING` (`task_unblock_prepared()`) whenever the blocking commit
  fails, which closes a stale-registration path (a later wake would have popped
  a task that was no longer blocked, losing the wakeup for a real waiter).
- `WAIT` with a non-block time is idempotent after EINTR: the child is not
  reaped until a call completes, and the exclusive reap claim is released
  before returning.
- Timed waits never restart internally for the whole timeout after an EINTR;
  the caller decides whether to retry with a fresh timeout (the userspace
  runtime loops at the call site where it needs to).
- A partial transfer is not an EINTR: `READ`/`FILE_WRITE`/`PIPE_READ`/
  `PIPE_WRITE` return the count already transferred, and a caller that needs
  all bytes advances its buffer (as `zeroos_runtime_write` does).
- `tests/abi_policy_test.c` covers the flag/version parts of the contract;
  the wait-queue unlink is exercised by the scheduler/process tests in
  `make check` and the boot certification.

## 10. Code gates

- `make abi-policy-test` — 52 host checks (`tests/abi_policy_test.c` +
  `kernel/abi_policy.c`), in `make check` and CI.
- `python3 userspace/tests/abi_consistency.py` — header parity
  (syscall IDs, error codes, feature bits, keycode/pointer enums, struct
  bodies).
- `userspace/tests/abi_compile.c` — every public wrapper compiles against the
  public header in `userspace-abi-check`.
- Boot: `ZEROOS: syscall ABI version, padding and flag policy self-test passed.`
  (milestone in `tools/boot_milestones.txt`; a non-zero
  `abi_policy_self_test()` panics the boot).
