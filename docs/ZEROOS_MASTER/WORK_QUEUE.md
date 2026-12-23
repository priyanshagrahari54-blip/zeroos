# ZEROOS work queue

Snapshot: 2026-12-23, `main` = `bf603bb`. Work from top to bottom. PR states change,
so run `bash tools/ai_status.sh` first and trust its output over this page.

Tick a task (`[x]`) only with evidence, and add the commit or CI run beside it.
**Owner** marks a step that an AI must not do without the owner's approval.

## Baseline

- CI on `bf603bb`: `ZEROOS Build` (includes the QEMU boots) and
  `ZEROOS Stage 1 Scheduler CI` both succeeded.
- Local host checks on `bf603bb`: `make elf` passed, 35 of 35 `tools/test_*.py`
  passed, and `make ZEROOS_ISO_ALLOW_UNBOOTABLE=1 check` passed.
- 34 PRs are open. `main` is far behind the real work: most of it is in PR #78.

## P0: put the existing work in one place

Do this before new features. New work on the old `main` creates more conflicts.

### [ ] Q1. Bring PR #78 up to date with `main`
PR #78 is the largest line of work: 481 files, including ACPI power-off, dynamic
linker, ASLR, recovery boot, guest network tests and the 600-second scheduler soak.
It already contains every commit of #103, #83 and #79, and most of the #80 audit.
Its CI was green, soak job included, on head `9cc35df`.

- Merge `main` into its branch, `arena/e702ceb1-zeroos`. Conflicts are in
  `.github/workflows/build.yml`, `Makefile`, `tools/boot_milestones.txt` and four
  documents. Keep the tests, steps and milestones of **both** sides.
- Do Q2 and Q3 on the same branch, because both bugs exist there too.
- If your tool is restricted to its own branch, merge #78 into that branch.
- Done when: all CI jobs are green on the new head. **Owner:** approve the merge.

### [ ] Q2. Fix D-63 (HIGH): page cache can freeze the whole system
`pc_get()` in `kernel/storage/pagecache.c`. When a disk read fails while another
task holds a reference, the invalid-page branch runs `continue` for ever, with
`pc_lock` held and IRQs disabled.

- Reproduced on `main` and on #78 with `audit_v20_pc_test.c` from PR #80. On `main`,
  after `tools/ai_status.sh` has fetched the PRs:

      git show origin/pr/80:audit_v20_pc_test.c > /tmp/pc.c
      echo 'void klog(const char *s){(void)s;}' > /tmp/klog.c
      gcc -std=c11 -w -Ikernel -Ikernel/storage -o /tmp/pc /tmp/pc.c /tmp/klog.c kernel/storage/pagecache.c
      /tmp/pc    # the program ends with "ALL PASSED" even when it confirms D-63

- The retry must release the lock and wait, or return the I/O error. It must not
  free a page that is still referenced.
- Done when: the harness no longer reports `livelock CONFIRMED`, the test is a
  permanent gate, and QEMU boot is green.

### [ ] Q3. Fix D-51 (MEDIUM): IPv6 firewall ignores rule direction
`net_fw_check_ipv6()` in `kernel/firewall.c` runs `flow.dir = rule->dir` inside the
loop, so an outbound-only ALLOW rule also admits inbound packets.

- Reproduced on `main` and on #78 with `audit_v13_fw_test.c` from PR #80:

      git show origin/pr/80:audit_v13_fw_test.c > /tmp/fw.c
      gcc -std=c11 -w -Ikernel -o /tmp/fw /tmp/fw.c kernel/firewall.c && /tmp/fw

- Done when: inbound and outbound cases are both tested in the host suite, and
  that harness passes.

### [ ] Q4. Confirm the fixes that `main` gets from #78
These are open on `main`; #78 contains a fix for each. Check them after the merge.

- D-34: DHCP never retries after `DHCP_FAILED` (`kernel/dhcp_core.c`).
- D-41: `zj_begin()` accepts more credits than the journal holds, so a truncate can
  be lost while reporting success (`kernel/storage/zjfs.c`).
- D-58: fatal fsck findings do not block a read-write mount (`zjfs.c`).
- D-47: `SYS_WAIT` timeout wrap (PR #103).

If Q1 is delayed, fix these on `main` in the order D-41, D-58, D-47, D-34.

### [ ] Q5. Clear the redundant PRs
**Owner:** approve the list before anyone closes a PR. Compare again on that day.

| PRs | Finding on 2026-12-23 |
|---|---|
| #98, #94, #90, #86 | Already in `main` (GPT backup check) |
| #99, #96 | Already in `main` (El Torito check) |
| #88 | Already in `main` (terminal UTF-8 bound) |
| #93, #89, #85 | Fix is in `main`. Only one CI step is missing: `tools/test_tlb_shootdown_wait_contract.py`. Add it, then close. |
| #95, #91 | #95 is identical to #100; #91 is an earlier version. Keep #100 until #78 lands. |
| #100 | Not in `main`. #78 has commits for the same fixes; compare after Q1. |
| #103, #83, #79 | Fully contained in #78; close after #78 merges. |
| #80 | Merge the reports and harnesses, or move the last three files (V19, V20 and its test) over after #78 lands. |
| #76 | Older version of the GPT fix; compare, then close. |
| #75, #70, #32, #25 | Old status documents; keep only facts that are still true. |
| #27, #26, #23 | Old and in conflict; check whether each idea is already in `main`. |
| #14, #9, #8, #4, #2 | Very old (264 to 536 commits behind). List any unique feature before closing. |

### [ ] Q6. Bring in the remaining large PRs, one at a time
Update each on the new `main`. Do not merge two together.

1. #105: storage read-ahead and stack growth. Its CI **failed** in the 600-second
   soak and in "Verify process child reap ownership"; fix those first. It has 27
   conflicts with #78.
2. #82 (draft): sandbox enforcement and signed updates. It has 17 conflicts with
   #78, and both change security code. Choose one design for each overlap.
3. #104: about 75,000 lines in userspace: media demuxer and codecs, TLS, HTTP/2 and
   HTTP/3, a JavaScript engine, layout and software WebGL/WebGPU. Its description
   is older than its code, so read the code. Its kernel is unchanged, so this is
   host-tested code, not a browser that runs inside ZEROOS yet. Its TLS and crypto
   code needs a security review before it handles real traffic.

## P1: make the operating system dependable

### [ ] Q7. Remaining audit findings
Work through D-01 to D-63 in the PR #80 reports, highest severity first. Reproduce
each on current `main` before fixing it, because several are already fixed (for
example D-01, D-02, D-05 and D-45). Record fixed, still open or rejected for each.

### [ ] Q8. Repository hygiene
Remove the stray tracked file whose name is `kernel/memory.c` plus a backtick, and
the two dangling gitlinks in `.claude/worktrees/`. #78 already does this.

### [ ] Q9. Stage 2: pipe, event and process lifecycle
Close GitHub issue #10 with evidence for partial writes, EAGAIN, ETIMEDOUT, close
wakeups and concurrent producer/consumer integrity.

### [ ] Q10. Stage 3: storage under failure
Interrupted writes, journal replay, fsck and full-disk cases, using repeated QEMU
power cuts. Every run must end with a clean host `fsck`.

### [ ] Q11. Stage 4: hardware robustness
Malformed device input, DMA and IRQ fault paths, USB, suspend and resume. Wi-Fi
has only a desktop-side model (`userspace/desktop/src/wifi.c`); no kernel driver.

## P2: product features

Check #78, #82 and #104 first: they already contain parts of Q13 to Q16.
Every item needs a design note, host tests and evidence from inside the guest.
Details: `ZEROOS_REMAINING_GAP_CLOSURE.md` and the `STAGE_*` documents.

### [ ] Q12. Stage 5: desktop at 1366x768 with keyboard, mouse and accessibility
### [ ] Q13. Stage 6: enforced permissions, signed updates, rollback, recovery boot
### [ ] Q14. Installer and recovery media (today the ISO is a live image only)
### [ ] Q15. Stage 7: media playback, native apps, browser engine, GPU driver
### [ ] Q16. Stage 8: Windows PE/Win32 runtime, Android runtime, games
### [ ] Q17. Stage 9: ZERO AI backend behind the existing permission broker

Q15 and Q16 are very large. A browser engine, a Vulkan driver or a Win32 runtime
is a project of its own. Split each into small tasks here, and prefer a reviewed
port of a compatibly licensed project over writing it again.

## P3: work an AI cannot finish alone

### [ ] Q18. Owner and hardware steps
- **Owner:** turn on branch protection for `main`, with both CI workflows required.
  It was off on 2026-12-23.
- **Owner:** test on the real Lenovo G560: boot, display, keyboard, disk, network,
  sound, heat and power-off. Save results in `docs/ZEROOS_MASTER/hardware/`.
- **Owner:** physical power-loss test on a spare disk with no important data.
- Stage 10 stays open until these results exist. QEMU cannot replace them.
