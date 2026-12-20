/* Host tests for the Section P GPU command/resource validation core.
 *
 * Covers: generation-tagged owner-bound surface handles, buffer size bounds,
 * privileged scanout memory refusal, the one-command queue bound, hung-GPU
 * detection and fail-closed state, reset-authority enforcement and handle
 * invalidation across reset, and per-client isolation/release. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gpu_core.h"

static int checks;

static void check(int cond, const char *what) {
    ++checks;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(cond);
    }
}

int main(void) {
    struct zd_gpu_core core;
    uint64_t h1 = 0, h2 = 0, h3 = 0, hpriv = 0;
    uint64_t bytes = 0;

    gpu_core_init(&core);
    check(gpu_core_hung(&core) == 0, "fresh core is ready");
    check(gpu_core_surface_count(&core) == 0, "fresh core has no surfaces");

    /* ---- surface creation: handle validation and bounds ---- */
    check(gpu_core_surface_create(&core, 1, 64, 64, 64 * 4, 0, 0, &h1) == 0 &&
              h1 != 0,
          "create a client surface");
    check(gpu_core_surface_create(&core, 2, 32, 32, 32 * 4, 0, 0, &h2) == 0 &&
              h2 != 0 && h2 != h1,
          "second client gets a distinct handle");
    check(gpu_core_surface_count(&core) == 2, "two live surfaces");
    check(gpu_core_surface_create(&core, 1, 64, 64, 64 * 4, 0, 0, &h3) == 0,
          "third surface created");

    /* zero owner / zero dimensions / bad stride / oversized are rejected */
    check(gpu_core_surface_create(&core, 0, 16, 16, 64, 0, 0, &hpriv) == -22,
          "owner 0 rejected");
    check(gpu_core_surface_create(&core, 1, 0, 16, 64, 0, 0, &hpriv) == -22,
          "zero width rejected");
    check(gpu_core_surface_create(&core, 1, 16, 16, 16 * 4 - 4, 0, 0,
                                  &hpriv) == -22,
          "stride smaller than a row rejected");
    check(gpu_core_surface_create(&core, 1, 8193, 16, 8193 * 4, 0, 0,
                                  &hpriv) == -22,
          "dimension above the ceiling rejected");
    check(gpu_core_surface_create(&core, 1, 1025, 1024, 1025 * 4, 0, 0,
                                  &hpriv) == -22,
          "surface above the 4 MiB ceiling rejected");
    check(gpu_core_surface_create(&core, 1, 1024, 1024, 1024 * 4, 0, 0,
                                  &hpriv) == 0 && hpriv != 0,
          "surface exactly at the 4 MiB ceiling accepted");
    check(gpu_core_surface_destroy(&core, 1, hpriv) == 0,
          "ceiling surface destroyed");
    check(core.stats.surfaces_rejected >= 5, "rejections counted");

    /* ---- privileged scanout memory cannot be allocated by a client ---- */
    check(gpu_core_surface_create(&core, 5, 64, 64, 64 * 4, 1, 1234, &hpriv) ==
              -1,
          "unprivileged privileged-surface request refused");
    check(core.stats.privileged_rejections == 1,
          "privileged rejection counted");
    check(gpu_core_surface_create(&core, 5, 64, 64, 64 * 4, 1,
                                  ZD_GPU_RESET_AUTHORITY, &hpriv) == 0 &&
              hpriv != 0,
          "kernel-authorised privileged surface created");

    /* ---- validate: rect bounds, ownership, staleness ---- */
    check(gpu_core_surface_validate(&core, 1, h1, 0, 0, 64, 64, &bytes) == 0,
          "full-surface rect valid");
    check(bytes == (uint64_t)(64 - 1U) * 64U * 4U + 64U * 4U,
          "validated span matches row pitch");
    check(gpu_core_surface_validate(&core, 1, h1, 60, 60, 8, 8, NULL) == -22,
          "rect past the right edge rejected");
    check(gpu_core_surface_validate(&core, 1, h1, 64, 0, 1, 1, NULL) == -22,
          "x at width rejected");
    check(gpu_core_surface_validate(&core, 1, h1, 0, 0, 0, 1, NULL) == -22,
          "zero width rect rejected");
    check(gpu_core_surface_validate(&core, 1, h1, 0xffffffffU, 0, 2, 2, NULL) ==
              -22,
          "overflowing rect rejected");
    check(gpu_core_surface_validate(&core, 2, h1, 0, 0, 64, 64, NULL) == -9,
          "foreign owner cannot use another client's handle");
    check(gpu_core_surface_validate(&core, 1, h2, 0, 0, 32, 32, NULL) == -9,
          "owner cannot use another client's handle");
    check(gpu_core_surface_validate(&core, 5, hpriv, 0, 0, 64, 64, NULL) == -9,
          "privileged surface is not client-mappable");
    check(gpu_core_surface_validate(&core, 1, 0, 0, 0, 1, 1, NULL) == -9,
          "null handle rejected");
    check(core.stats.handle_rejections == 3, "handle rejections counted");
    check(core.stats.privileged_rejections >= 2,
          "privileged-surface use counted");

    /* ---- destroy and stale handle ---- */
    check(gpu_core_surface_destroy(&core, 2, h1) == -9,
          "foreign owner cannot destroy");
    check(gpu_core_surface_destroy(&core, 5, hpriv) == -1,
          "privileged surface not client-destroyable");
    check(gpu_core_surface_destroy(&core, 1, h3) == 0, "owner destroys h3");
    check(gpu_core_surface_destroy(&core, 1, h3) == -9,
          "double destroy rejected");
    check(gpu_core_surface_validate(&core, 1, h3, 0, 0, 1, 1, NULL) == -9,
          "destroyed handle is stale");
    {
        uint64_t reused = 0;
        check(gpu_core_surface_create(&core, 1, 64, 64, 64 * 4, 0, 0,
                                      &reused) == 0 &&
                  reused != h3,
              "slot reuse gets a new generation");
        check(gpu_core_surface_validate(&core, 1, h3, 0, 0, 1, 1, NULL) == -9,
              "old handle still stale after slot reuse");
        check(gpu_core_surface_validate(&core, 1, reused, 0, 0, 64, 64, NULL) ==
                  0,
              "new generation handle works");
        check(gpu_core_surface_destroy(&core, 1, reused) == 0,
              "new handle destroyed");
    }

    /* ---- bounded command queue: one command in flight ---- */
    check(gpu_core_begin_command(&core, 100) == 0, "first command begins");
    check(gpu_core_begin_command(&core, 100) == -16,
          "second concurrent command refused (queue bound)");
    check(core.stats.commands_rejected == 1, "rejection counted");
    check(gpu_core_end_command(&core, 101, 1) == 0, "command ends in time");
    check(gpu_core_hung(&core) == 0, "still ready after a normal command");
    check(core.stats.commands_completed == 1, "completion counted");
    check(gpu_core_end_command(&core, 102, 1) == -22,
          "end with nothing in flight rejected");

    /* ---- hung GPU: timeout marks hung and fails closed ---- */
    check(gpu_core_begin_command(&core, 200) == 0, "command begins");
    gpu_core_tick(&core, 200 + ZD_GPU_COMMAND_TIMEOUT_TICKS);
    check(gpu_core_hung(&core) == 0, "exactly at the timeout is not hung");
    gpu_core_tick(&core, 200 + ZD_GPU_COMMAND_TIMEOUT_TICKS + 1);
    check(gpu_core_hung(&core) == 1, "overrunning command marks core hung");
    check(core.stats.hangs == 1, "hang counted");
    check(gpu_core_begin_command(&core, 300) == -5,
          "hung core fails closed (-EIO)");
    /* The watchdog already abandoned the command, so a late end finds
     * nothing in flight and must not clear the hung state. */
    check(gpu_core_end_command(&core, 301, 1) == -22,
          "late end finds no command in flight");
    check(gpu_core_hung(&core) == 1, "late completion does not clear hang");

    /* ---- reset ownership + handle invalidation ---- */
    check(gpu_core_reset(&core, 0) == -1,
          "reset without authority refused");
    check(gpu_core_reset(&core, 1234) == -1,
          "reset with wrong token refused");
    check(gpu_core_hung(&core) == 1, "refused reset leaves core hung");
    check(gpu_core_reset(&core, ZD_GPU_RESET_AUTHORITY) == 0,
          "authorised reset succeeds");
    check(gpu_core_hung(&core) == 0, "core ready after reset");
    check(core.stats.resets == 1, "reset counted");
    check(gpu_core_surface_count(&core) == 0,
          "reset invalidates every surface");
    check(gpu_core_surface_validate(&core, 1, h1, 0, 0, 64, 64, NULL) == -9,
          "pre-reset handle is stale after reset");
    check(gpu_core_surface_validate(&core, 2, h2, 0, 0, 32, 32, NULL) == -9,
          "second client's handle also stale after reset");
    /* Recovery: a new command and new surface work after reset. */
    check(gpu_core_surface_create(&core, 1, 64, 64, 64 * 4, 0, 0, &h1) == 0,
          "post-reset surface creation works");
    check(gpu_core_begin_command(&core, 400) == 0 &&
              gpu_core_end_command(&core, 401, 1) == 0,
          "post-reset command works");

    /* ---- client isolation: releasing one client leaves others intact ---- */
    check(gpu_core_surface_create(&core, 2, 32, 32, 32 * 4, 0, 0, &h2) == 0,
          "client 2 surface before release");
    check(gpu_core_release_owner(&core, 1) == 1,
          "release drops only owner 1's surface");
    check(gpu_core_surface_validate(&core, 1, h1, 0, 0, 64, 64, NULL) == -9,
          "released owner's handle is stale");
    check(gpu_core_surface_validate(&core, 2, h2, 0, 0, 32, 32, NULL) == 0,
          "other client's surface untouched");
    check(gpu_core_release_owner(&core, 2) == 1,
          "release drops owner 2's surface");
    check(gpu_core_release_owner(&core, 2) == 0,
          "second release for the same owner drops nothing");
    check(gpu_core_surface_count(&core) == 0, "all client surfaces released");

    /* ---- surface table bound ---- */
    {
        uint64_t handles[ZD_GPU_MAX_SURFACES];
        for (uint32_t i = 0; i < ZD_GPU_MAX_SURFACES; ++i)
            check(gpu_core_surface_create(&core, 7 + i, 16, 16, 16 * 4, 0, 0,
                                          &handles[i]) == 0,
                  "fill the surface table");
        check(gpu_core_surface_create(&core, 9, 16, 16, 16 * 4, 0, 0, &hpriv) ==
                  -28,
              "surface table full is refused");
        check(gpu_core_release_owner(&core, 7) == 1,
              "release the first fill surface");
    }
    /* NULL core guards. */
    check(gpu_core_surface_create(0, 1, 16, 16, 64, 0, 0, &h1) == -22,
          "NULL core create rejected");
    check(gpu_core_surface_validate(0, 1, h1, 0, 0, 1, 1, NULL) == -22,
          "NULL core validate rejected");
    check(gpu_core_reset(0, ZD_GPU_RESET_AUTHORITY) == -22,
          "NULL core reset rejected");
    check(gpu_core_hung(0) == 0 && gpu_core_surface_count(0) == 0,
          "NULL core queries safe");

    printf("gpu-core-test: checks=%d PASS\n", checks);
    return 0;
}
