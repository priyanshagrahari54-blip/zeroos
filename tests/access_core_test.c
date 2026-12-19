/*
 * Host tests for the access-control core (kernel/access_core.c).
 *
 * Covers the published contract: credential downgrade/one-way rules, file
 * permission and symlink-following checks, password record encoding and
 * fail-closed decoding, rate-limited authentication, session lock/logout
 * capability revocation, and strict shutdown phase ordering with escalation.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "access_core.h"

static int checks;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(condition);
    }
}

static void make_record(uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
                        const char *password) {
    static const uint8_t salt[ZEROOS_ACCESS_SALT_LEN] = {
        0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
        0x98, 0xa9, 0xba, 0xcb, 0xdc, 0xed, 0xfe, 0x0f
    };
    uint8_t hash[ZEROOS_ACCESS_HASH_LEN];
    zeroos_access_hash_password(salt, password, (uint32_t)strlen(password),
                                ZEROOS_ACCESS_ITERATIONS, hash);
    check(zeroos_access_password_encode(record, salt,
                                        ZEROOS_ACCESS_ITERATIONS, hash) == 0,
          "encode valid record");
}

int main(void) {
    struct zeroos_cred cred = { 0, 0 };
    uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD];
    uint8_t salt[ZEROOS_ACCESS_SALT_LEN];
    uint8_t hash[ZEROOS_ACCESS_HASH_LEN];
    uint32_t iterations = 0;
    struct zeroos_access_userdb db;
    struct zeroos_access_account *account = 0;
    struct zeroos_session_table sessions;
    struct zeroos_shutdown_state shutdown;
    uint32_t slot = 0, i;

    check(zeroos_access_core_self_test() == 0, "published core self-test");

    /* Credentials. */
    check(zeroos_cred_is_root(&cred) == 1, "uid0 is root");
    check(zeroos_cred_set(&cred, 1000, 2000) == ZEROOS_ACCESS_OK,
          "root may set credentials");
    check(cred.uid == 1000 && cred.gid == 2000, "credentials applied");
    check(zeroos_cred_is_root(&cred) == 0, "uid1000 is not root");
    check(zeroos_cred_set(&cred, 0, 0) == ZEROOS_ACCESS_EPERM,
          "non-root cannot regain root");
    check(cred.uid == 1000 && cred.gid == 2000, "refused set is a no-op");
    check(zeroos_cred_set(0, 0, 0) == ZEROOS_ACCESS_EINVAL,
          "NULL credential rejected");
    check(zeroos_cred_is_root(0) == 0, "NULL credential is not root");

    /* File access. */
    check(zeroos_access_check(0, 0, 0000, 1000, 1000, ZEROOS_ACCESS_MAY_READ) == 0,
          "root bypasses mode");
    check(zeroos_access_check(1000, 1000, 0400, 1000, 1000, ZEROOS_ACCESS_MAY_READ) == 0,
          "owner read allowed");
    check(zeroos_access_check(1000, 1000, 0400, 1000, 1000, ZEROOS_ACCESS_MAY_WRITE) ==
          ZEROOS_ACCESS_EACCES, "owner write denied");
    check(zeroos_access_check(1001, 2000, 0040, 1000, 2000, ZEROOS_ACCESS_MAY_READ) == 0,
          "group read allowed");
    check(zeroos_access_check(1001, 2000, 0040, 1000, 2000, ZEROOS_ACCESS_MAY_EXEC) ==
          ZEROOS_ACCESS_EACCES, "group exec denied");
    check(zeroos_access_check(1001, 2001, 0004, 1000, 2000, ZEROOS_ACCESS_MAY_READ) == 0,
          "other read allowed");
    check(zeroos_access_check(1001, 2001, 0004, 1000, 2000, ZEROOS_ACCESS_MAY_WRITE) ==
          ZEROOS_ACCESS_EACCES, "other write denied");
    check(zeroos_access_check(1000, 1000, 0777, 1000, 1000, 0xffU) ==
          ZEROOS_ACCESS_EINVAL, "unknown may bits rejected");
    check(zeroos_access_check(1000, 1000, 0777, 1000, 1000,
                              ZEROOS_ACCESS_MAY_READ | ZEROOS_ACCESS_MAY_WRITE |
                              ZEROOS_ACCESS_MAY_EXEC) == 0, "combined mask allowed");
    check(zeroos_access_check(1000, 1000, 0777, 1000, 1000,
                              ZEROOS_ACCESS_MAY_READ | ZEROOS_ACCESS_MAY_EXEC) == 0,
          "partial combined mask allowed");
    check(zeroos_access_check(1000, 1000, 0100, 1000, 1000,
                              ZEROOS_ACCESS_MAY_READ | ZEROOS_ACCESS_MAY_EXEC) ==
          ZEROOS_ACCESS_EACCES, "missing one bit denies whole request");

    /* Symlink following and mode sanitization. */
    check(zeroos_access_follow_symlink(1000, 1000, 0111, 1000, 1000) == 0,
          "symlink follow with search permission");
    check(zeroos_access_follow_symlink(1000, 1000, 0666, 1000, 1000) ==
          ZEROOS_ACCESS_EACCES, "symlink follow without search permission");
    check(zeroos_access_follow_symlink(0, 0, 0000, 1000, 1000) == 0,
          "root may follow a symlink");
    check(zeroos_access_sanitize_mode(0, 07777U) == 07777U,
          "root keeps setuid/setgid");
    check(zeroos_access_sanitize_mode(1000, 06777U) == 0777U,
          "non-root loses setuid/setgid");
    check(zeroos_access_sanitize_mode(1000, 0xffffU) == 01777U,
          "non-root keeps sticky but loses setuid/setgid");
    check(zeroos_access_sanitize_mode(0, 0100755U) == 0755U,
          "file-type bits do not leak into permissions");
    check(zeroos_access_sanitize_mode(0, 0104755U) == 04755U,
          "root mode keeps setuid");

    /* Password records. */
    make_record(record, "s3cret");
    check(zeroos_access_password_decode(record, salt, &iterations, hash) == 0,
          "decode valid record");
    check(iterations == ZEROOS_ACCESS_ITERATIONS, "iteration count preserved");
    check(memcmp(salt, record + 8, ZEROOS_ACCESS_SALT_LEN) == 0, "salt field");
    check(memcmp(hash, record + 28, ZEROOS_ACCESS_HASH_LEN) == 0, "hash field");
    check(record[0] == 'Z' && record[4] == '-' && record[6] == '1' && record[7] == 0,
          "record magic");
    check(zeroos_access_password_verify(record, "s3cret", 6) == 0,
          "correct password verifies");
    check(zeroos_access_password_verify(record, "s3creT", 6) == ZEROOS_ACCESS_EAUTH,
          "wrong password rejected");
    check(zeroos_access_password_verify(record, "", 0) == ZEROOS_ACCESS_EAUTH,
          "empty password rejected");
    check(zeroos_access_password_verify(record, "s3cret ", 7) == ZEROOS_ACCESS_EAUTH,
          "length-sensitive comparison");
    check(zeroos_access_password_verify(0, "x", 1) == ZEROOS_ACCESS_EINVAL,
          "NULL record rejected");

    /* Tampered / malformed records fail closed. */
    {
        uint8_t bad[ZEROOS_ACCESS_PASSWORD_RECORD];
        memcpy(bad, record, sizeof(bad));
        bad[7] = 1;
        check(zeroos_access_password_decode(bad, 0, 0, 0) == ZEROOS_ACCESS_EINVAL,
              "bad magic rejected");
        memcpy(bad, record, sizeof(bad));
        bad[24] = 0;
        bad[25] = 0;
        bad[26] = 0;
        bad[27] = 0;
        check(zeroos_access_password_decode(bad, 0, 0, 0) == ZEROOS_ACCESS_EINVAL,
              "zero iterations rejected");
        memcpy(bad, record, sizeof(bad));
        bad[24] = 0x00;
        bad[25] = 0x10;
        bad[26] = 0;
        bad[27] = 0; /* 1 Mi iterations */
        check(zeroos_access_password_decode(bad, 0, 0, 0) == ZEROOS_ACCESS_EINVAL,
              "excessive iterations rejected");
        memcpy(bad, record, sizeof(bad));
        bad[62] = 0x01;
        check(zeroos_access_password_decode(bad, 0, 0, 0) == ZEROOS_ACCESS_EINVAL,
              "non-zero reserved tail rejected");
        memcpy(bad, record, sizeof(bad));
        bad[30] ^= 0x80;
        check(zeroos_access_password_verify(bad, "s3cret", 6) == ZEROOS_ACCESS_EAUTH,
              "flipped hash bit fails verification");
    }
    check(zeroos_access_password_encode(record, salt, 0, hash) ==
          ZEROOS_ACCESS_EINVAL, "encode rejects zero iterations");
    check(zeroos_access_password_encode(record, salt,
                                        ZEROOS_ACCESS_ITERATIONS_MAX + 1U,
                                        hash) == ZEROOS_ACCESS_EINVAL,
          "encode rejects oversized iterations");
    check(zeroos_access_password_encode(record, 0, ZEROOS_ACCESS_ITERATIONS, hash) ==
          ZEROOS_ACCESS_EINVAL, "encode rejects NULL salt");
    {
        uint8_t a[32], b[32];
        for (i = 0; i < sizeof(a); ++i) {
            a[i] = (uint8_t)i;
            b[i] = (uint8_t)i;
        }
        check(zeroos_access_compare(a, b, sizeof(a)) == 0, "compare equal");
        b[31] ^= 0x01;
        check(zeroos_access_compare(a, b, sizeof(a)) != 0, "compare last-byte diff");
        b[31] ^= 0x01;
        b[0] ^= 0x01;
        check(zeroos_access_compare(a, b, sizeof(a)) != 0, "compare first-byte diff");
        check(zeroos_access_compare(a, b, 0) == 0, "zero-length compare equal");
    }

    /* Different salts produce different hashes for the same password. */
    {
        uint8_t salt2[ZEROOS_ACCESS_SALT_LEN];
        uint8_t hash2[ZEROOS_ACCESS_HASH_LEN];
        memcpy(salt2, salt, sizeof(salt2));
        salt2[0] ^= 0xff;
        zeroos_access_hash_password(salt2, "s3cret", 6,
                                    ZEROOS_ACCESS_ITERATIONS, hash2);
        check(memcmp(hash, hash2, sizeof(hash)) != 0, "salt changes hash");
        zeroos_access_hash_password(salt, "s3cret", 6,
                                    ZEROOS_ACCESS_ITERATIONS + 1U, hash2);
        check(memcmp(hash, hash2, sizeof(hash)) != 0, "iterations change hash");
    }

    /* Authentication and rate limiting. */
    zeroos_access_userdb_init(&db);
    check(zeroos_access_userdb_add(&db, "root", 0, 0, record) == 0, "add root");
    check(zeroos_access_userdb_add(&db, "alice", 1000, 1000, record) == 0,
          "add alice");
    check(zeroos_access_userdb_add(&db, "alice", 1001, 1000, record) ==
          ZEROOS_ACCESS_EINVAL, "duplicate name rejected");
    check(zeroos_access_userdb_add(&db, "bob", 1000, 1000, record) ==
          ZEROOS_ACCESS_EINVAL, "duplicate uid rejected");
    check(zeroos_access_userdb_add(&db, 0, 1002, 1002, record) ==
          ZEROOS_ACCESS_EINVAL, "NULL name rejected");
    {
        uint8_t bad_record[ZEROOS_ACCESS_PASSWORD_RECORD];
        memset(bad_record, 0, sizeof(bad_record));
        check(zeroos_access_userdb_add(&db, "bad", 1002, 1002, bad_record) ==
              ZEROOS_ACCESS_EINVAL, "malformed password record rejected");
    }
    check(zeroos_access_userdb_add(0, "x", 1003, 1003, record) ==
          ZEROOS_ACCESS_EINVAL, "NULL database rejected");
    check(zeroos_access_authenticate(0, "alice", "s3cret", 6, 0, &account) ==
          ZEROOS_ACCESS_EINVAL, "authenticate NULL database");
    check(zeroos_access_authenticate(&db, "carol", "s3cret", 6, 0, &account) ==
          ZEROOS_ACCESS_ENOENT, "unknown account");
    check(zeroos_access_authenticate(&db, "alice", "nope", 4, 0, &account) ==
          ZEROOS_ACCESS_EAUTH, "wrong password");
    check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 1, &account) == 0,
          "correct password after a failure succeeds");
    check(account && account->uid == 1000 && account->gid == 1000,
          "authenticated account identity");
    for (i = 0; i < ZEROOS_ACCESS_LOCKOUT_MAX; ++i)
        check(zeroos_access_authenticate(&db, "alice", "wrong", 5, 2, &account) ==
              ZEROOS_ACCESS_EAUTH, "wrong password counted");
    check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 3, &account) ==
          ZEROOS_ACCESS_ELOCKED, "locked account refuses even correct password");
    check(zeroos_access_authenticate(&db, "alice", "wrong", 5, 20, &account) ==
          ZEROOS_ACCESS_ELOCKED, "still locked inside the window");
    check(zeroos_access_authenticate(&db, "alice", "s3cret", 6,
                                     ZEROOS_ACCESS_LOCKOUT_TICKS + 3,
                                     &account) == 0, "lockout expires");
    for (i = 0; i < ZEROOS_ACCESS_LOCKOUT_MAX - 1U; ++i)
        check(zeroos_access_authenticate(&db, "alice", "wrong", 5, 50, &account) ==
              ZEROOS_ACCESS_EAUTH, "below threshold");
    check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 51, &account) == 0,
          "success resets the failure counter");

    /* --- Lost-credential recovery path (gap closure J). --- */
    {
        uint8_t fresh[ZEROOS_ACCESS_PASSWORD_RECORD];
        make_record(fresh, "recovered-pass");
        /* Only root may recover a credential; the account owner cannot. */
        check(zeroos_access_userdb_recover_password(&db, 1000, "alice", fresh, 0) ==
              ZEROOS_ACCESS_EPERM, "non-root recovery refused");
        check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 52, &account) == 0,
              "refused recovery leaves the old credential valid");
        /* A malformed replacement record is refused and changes nothing. */
        {
            uint8_t bad[ZEROOS_ACCESS_PASSWORD_RECORD];
            memset(bad, 0, sizeof(bad));
            check(zeroos_access_userdb_recover_password(&db, 0, "alice", bad, 0) ==
                  ZEROOS_ACCESS_EINVAL, "malformed recovery record refused");
            check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 53, &account) == 0,
                  "malformed recovery leaves the old credential valid");
        }
        check(zeroos_access_userdb_recover_password(&db, 0, "nobody", fresh, 0) ==
              ZEROOS_ACCESS_ENOENT, "recovery of unknown account");
        check(zeroos_access_userdb_recover_password(0, 0, "alice", fresh, 0) ==
              ZEROOS_ACCESS_EINVAL, "recovery NULL database");
        check(zeroos_access_userdb_recover_password(&db, 0, "alice", 0, 0) ==
              ZEROOS_ACCESS_EINVAL, "recovery NULL record");
        /* Lock the account first: recovery must clear the lockout as well as
         * replace the password (a lost credential is usually also locked). */
        for (i = 0; i < ZEROOS_ACCESS_LOCKOUT_MAX; ++i)
            check(zeroos_access_authenticate(&db, "alice", "wrong", 5, 60, &account) ==
                  ZEROOS_ACCESS_EAUTH, "lock before recovery");
        check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 61, &account) ==
              ZEROOS_ACCESS_ELOCKED, "account locked before recovery");
        check(zeroos_access_userdb_recover_password(&db, 0, "alice", fresh,
                                                    &account) == 0,
              "root recovery succeeds");
        check(account && account->uid == 1000 &&
              account->recovery_resets == 1 && account->failures == 0 &&
              account->locked_until == 0 && account->auth_enabled == 1,
              "recovery clears lockout and counts the reset");
        /* The old password is gone; the replacement works immediately, even
         * inside the lockout window that was armed before recovery. */
        check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 62, &account) ==
              ZEROOS_ACCESS_EAUTH, "old password rejected after recovery");
        check(zeroos_access_authenticate(&db, "alice", "recovered-pass", 14, 62,
                                         &account) == 0,
              "new password accepted after recovery");
        check(zeroos_access_userdb_recover_password(&db, 0, "alice", record,
                                                    &account) == 0 &&
              account && account->recovery_resets == 2,
              "recovery is repeatable and counted");
        check(zeroos_access_authenticate(&db, "alice", "s3cret", 6, 63, &account) == 0,
              "restored password works again");
    }

    /* --- Fast user switching: one console owner, concurrent sessions. --- */
    {
        struct zeroos_session_table switch_table;
        uint32_t console = 0, desktop = 0, background = 0;
        zeroos_session_table_init(&switch_table);
        /* The first DISPLAY session becomes the console owner. */
        check(zeroos_session_open(&switch_table, "alice", 1000, 1000,
                                  ZEROOS_SESSION_CAP_FILES |
                                  ZEROOS_SESSION_CAP_DISPLAY,
                                  100, &console) == 0 &&
              console == 0, "console session opens ACTIVE");
        check(zeroos_session_console_slot(&switch_table) == 0,
              "first display session owns the console");
        /* A second user logs in while the first is logged in: the session is
         * created LOCKED (live, authenticated, zero effective capabilities). */
        check(zeroos_session_open(&switch_table, "bob", 1001, 1000,
                                  ZEROOS_SESSION_CAP_FILES |
                                  ZEROOS_SESSION_CAP_DISPLAY,
                                  101, &desktop) == 0 &&
              desktop == 1, "second user session opens");
        check(switch_table.sessions[desktop].state == ZEROOS_SESSION_LOCKED,
              "second display session starts locked");
        check(zeroos_session_effective_caps(&switch_table, desktop) == 0,
              "background session has no effective capabilities");
        check(zeroos_session_has_cap(&switch_table, desktop,
                                     ZEROOS_SESSION_CAP_FILES) == ZEROOS_ACCESS_EPERM,
              "background session cannot use files");
        /* A non-display session (service) is unaffected by console ownership. */
        check(zeroos_session_open(&switch_table, "svc", 1002, 1000,
                                  ZEROOS_SESSION_CAP_FILES, 102,
                                  &background) == 0 &&
              switch_table.sessions[background].state == ZEROOS_SESSION_ACTIVE,
              "non-display session stays active");
        /* A third user session is also admitted (concurrency is not capped at
         * two) and also starts off-console. */
        {
            uint32_t third = 0;
            check(zeroos_session_open(&switch_table, "carol", 1003, 1003,
                                      ZEROOS_SESSION_CAP_FILES |
                                      ZEROOS_SESSION_CAP_DISPLAY,
                                      103, &third) == 0 &&
                  third != console && third != desktop,
                  "console ownership does not block concurrency");
            check(switch_table.sessions[third].state == ZEROOS_SESSION_LOCKED,
                  "third display session starts locked");
            /* Unlocking another DISPLAY session cannot steal the console
             * while a console owner is active. */
            check(zeroos_session_unlock(&switch_table, desktop) ==
                  ZEROOS_ACCESS_EPERM,
                  "cannot unlock a second display session onto the console");
            check(zeroos_session_switch_console(&switch_table, third) == 0,
                  "third session can take the console");
            check(zeroos_session_console_slot(&switch_table) == (int32_t)third,
                  "third session owns the console");
            check(switch_table.sessions[console].state == ZEROOS_SESSION_LOCKED,
                  "previous console owner locked by the third switch");
            check(zeroos_session_logout(&switch_table, third) == 0,
                  "logout the third session");
        }
        /* Switch: bob takes the console, alice is locked and keeps her
         * identity so she can switch back without re-authenticating. */
        check(zeroos_session_switch_console(&switch_table, desktop) == 0,
              "switch console to bob");
        check(switch_table.sessions[desktop].state == ZEROOS_SESSION_ACTIVE,
              "switched-in session is active");
        check(switch_table.sessions[console].state == ZEROOS_SESSION_LOCKED,
              "switched-out session stays locked");
        check(zeroos_session_effective_caps(&switch_table, console) == 0,
              "switched-out session has no effective capabilities");
        check(zeroos_session_console_slot(&switch_table) == (int32_t)desktop,
              "console owner moved");
        check(zeroos_session_has_cap(&switch_table, desktop,
                                     ZEROOS_SESSION_CAP_DISPLAY) == 0,
              "switched-in session may use the console");
        check(zeroos_session_has_cap(&switch_table, desktop,
                                     ZEROOS_SESSION_CAP_FILES) == 0,
              "switched-in session keeps its own grants");
        check(switch_table.sessions[desktop].uid == 1001 &&
              switch_table.sessions[console].uid == 1000,
              "identities preserved across the switch");
        check(zeroos_session_switch_console(&switch_table, desktop) == 0,
              "switch to the current owner is idempotent");
        /* Both directions: no re-authentication, no hidden capability. */
        check(zeroos_session_switch_console(&switch_table, console) == 0,
              "switch back to alice");
        check(zeroos_session_console_slot(&switch_table) == (int32_t)console &&
              switch_table.sessions[desktop].state == ZEROOS_SESSION_LOCKED,
              "console returns to alice");
        /* A session without DISPLAY can never be switched to the console. */
        check(zeroos_session_switch_console(&switch_table, background) ==
              ZEROOS_ACCESS_EINVAL, "non-display session refused as switch target");
        check(zeroos_session_console_slot(&switch_table) == (int32_t)console,
              "refused switch leaves the console owner unchanged");
        check(zeroos_session_switch_console(&switch_table, 99) ==
              ZEROOS_ACCESS_EBADF, "out-of-range switch target");
        check(zeroos_session_switch_console(0, 0) == ZEROOS_ACCESS_EBADF,
              "NULL table switch target");
        /* A logged-out session is not a switch target. */
        check(zeroos_session_logout(&switch_table, desktop) == 0,
              "logout switched-out session");
        check(zeroos_session_switch_console(&switch_table, desktop) ==
              ZEROOS_ACCESS_EINVAL, "logged-out session is not switchable");
        /* Logging out the console owner frees the console: a locked DISPLAY
         * session may then unlock (it becomes the console owner), and the
         * next fresh DISPLAY login also becomes the console owner. */
        check(zeroos_session_logout(&switch_table, console) == 0,
              "logout the console owner");
        check(zeroos_session_console_slot(&switch_table) == -1,
              "logout releases the console");
        {
            uint32_t unlock_slot = 0;
            check(zeroos_session_open(&switch_table, "erin", 1005, 1005,
                                      ZEROOS_SESSION_CAP_FILES |
                                      ZEROOS_SESSION_CAP_DISPLAY,
                                      105, &unlock_slot) == 0 &&
                  switch_table.sessions[unlock_slot].state ==
                      ZEROOS_SESSION_ACTIVE,
                  "first display session after logout owns the console");
            check(zeroos_session_lock(&switch_table, unlock_slot) == 0 &&
                  zeroos_session_console_slot(&switch_table) == -1,
                  "locking the console owner frees the console");
            check(zeroos_session_unlock(&switch_table, unlock_slot) == 0 &&
                  zeroos_session_console_slot(&switch_table) ==
                      (int32_t)unlock_slot,
                  "unlock reclaims a free console");
            zeroos_session_logout(&switch_table, unlock_slot);
        }
        {
            uint32_t fresh_slot = 0;
            check(zeroos_session_open(&switch_table, "dave", 1004, 1004,
                                      ZEROOS_SESSION_CAP_FILES |
                                      ZEROOS_SESSION_CAP_DISPLAY,
                                      104, &fresh_slot) == 0 &&
                  zeroos_session_console_slot(&switch_table) ==
                      (int32_t)fresh_slot,
                  "console free after logout is reclaimed");
            zeroos_session_logout(&switch_table, fresh_slot);
        }
        {
            uint32_t empty = 7;
            zeroos_session_table_init(&switch_table);
            check(zeroos_session_console_slot(&switch_table) == -1,
                  "no console owner on an empty table");
            check(zeroos_session_switch_console(&switch_table, empty) ==
                  ZEROOS_ACCESS_EBADF, "free slot is not a switch target");
        }
    }

    /* Session table: open, capabilities, lock/unlock, revoke, logout. */
    zeroos_session_table_init(&sessions);
    check(zeroos_session_open(&sessions, "alice", 1000, 1000,
                              ZEROOS_SESSION_CAP_FILES, 10, &slot) == 0,
          "session open");
    check(slot == 0, "first session slot");
    check(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) == 0,
          "granted capability allowed");
    check(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_IPC) ==
          ZEROOS_ACCESS_EPERM, "ungranted capability denied");
    check(zeroos_session_lock(&sessions, slot) == 0, "lock session");
    check(zeroos_session_lock(&sessions, slot) == 0, "lock idempotent");
    check(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) ==
          ZEROOS_ACCESS_EPERM, "locked session has no capabilities");
    check(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_IPC) ==
          ZEROOS_ACCESS_EPERM, "locked session capability check");
    check(zeroos_session_idle(&sessions, slot, 11, 100) == 1, "locked counts as idle");
    check(zeroos_session_unlock(&sessions, slot) == 0, "unlock session");
    check(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) == 0,
          "unlocked session restores capabilities");
    check(zeroos_session_idle(&sessions, slot, 11, 100) == 0, "active not idle");
    check(zeroos_session_idle(&sessions, slot, 111, 100) == 1, "idle past window");
    zeroos_session_touch(&sessions, slot, 111);
    check(zeroos_session_idle(&sessions, slot, 111, 100) == 0, "touch resets idle");
    check(zeroos_session_revoke(&sessions, slot, ZEROOS_SESSION_CAP_FILES) ==
          ZEROOS_SESSION_CAP_FILES, "revoke clears granted bit");
    check(zeroos_session_effective_caps(&sessions, slot) == 0,
          "revoked session has no capabilities");
    check(zeroos_session_revoke(&sessions, slot, ZEROOS_SESSION_CAP_FILES) == 0,
          "second revoke is a no-op");
    check(zeroos_session_logout(&sessions, slot) == 0, "logout");
    check(zeroos_session_logout(&sessions, slot) == 0, "logout idempotent");
    check(zeroos_session_unlock(&sessions, slot) == ZEROOS_ACCESS_EPERM,
          "logged-out session cannot unlock");
    check(zeroos_session_lock(&sessions, slot) == ZEROOS_ACCESS_EPERM,
          "logged-out session cannot lock");
    check(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) ==
          ZEROOS_ACCESS_EPERM, "logged-out session capability denied");
    check(zeroos_session_effective_caps(&sessions, slot) == 0,
          "logged-out session has no capabilities");
    /* Slot reuse must advance the generation so a handle minted for the
     * previous occupant cannot alias a new session on the same slot. */
    {
        struct zeroos_session_table reuse;
        uint32_t a = 0, b = 0, c = 0;
        zeroos_session_table_init(&reuse);
        check(zeroos_session_open(&reuse, "one", 0, 0, ZEROOS_SESSION_CAP_ALL,
                                  1, &a) == 0, "reuse open 1");
        check(reuse.sessions[a].generation == 1, "first generation is 1");
        check(zeroos_session_logout(&reuse, a) == 0, "reuse logout 1");
        check(zeroos_session_open(&reuse, "two", 0, 0, ZEROOS_SESSION_CAP_FILES,
                                  2, &b) == 0, "reuse open 2");
        check(b == a, "reused slot index");
        check(reuse.sessions[b].generation == 2,
              "generation advanced across reuse");
        check(zeroos_session_logout(&reuse, b) == 0, "reuse logout 2");
        check(zeroos_session_open(&reuse, "three", 0, 0, ZEROOS_SESSION_CAP_FILES,
                                  3, &c) == 0, "reuse open 3");
        check(reuse.sessions[c].generation == 3,
              "generation advanced again across reuse");
    }
    check(zeroos_session_lock(&sessions, 7) == ZEROOS_ACCESS_EBADF,
          "empty session slot rejected");
    check(zeroos_session_lock(&sessions, ZEROOS_ACCESS_MAX_SESSIONS) ==
          ZEROOS_ACCESS_EBADF, "out-of-range slot rejected");
    check(zeroos_session_has_cap(&sessions, slot, 0) == ZEROOS_ACCESS_EINVAL,
          "zero capability query is invalid");
    check(zeroos_session_open(&sessions, "b", 0, 0, 1ULL << 40, 0, &slot) ==
          ZEROOS_ACCESS_EINVAL, "unknown capability bit rejected");
    check(zeroos_session_open(&sessions, "", 0, 0, 0, 0, &slot) ==
          ZEROOS_ACCESS_EINVAL, "empty session name rejected");
    check(zeroos_session_open(&sessions, 0, 0, 0, 0, 0, &slot) ==
          ZEROOS_ACCESS_EINVAL, "NULL session name rejected");
    /* Fill the table and confirm exhaustion is reported, not overwritten. */
    zeroos_session_table_init(&sessions);
    for (i = 0; i < ZEROOS_ACCESS_MAX_SESSIONS; ++i)
        check(zeroos_session_open(&sessions, "s", 1000 + i, 1000,
                                  ZEROOS_SESSION_CAP_FILES, 0, &slot) == 0,
              "open session slot");
    check(zeroos_session_open(&sessions, "s", 2000, 1000,
                              ZEROOS_SESSION_CAP_FILES, 0, &slot) ==
          ZEROOS_ACCESS_ELIMIT, "session table exhaustion");
    check(zeroos_session_logout(&sessions, 0) == 0, "logout frees slot");
    check(zeroos_session_open(&sessions, "reuse", 2000, 1000,
                              ZEROOS_SESSION_CAP_FILES, 0, &slot) == 0 &&
          slot == 0, "logout slot reused");

    /* Shutdown ordering. */
    zeroos_shutdown_init(&shutdown);
    check(zeroos_shutdown_next_phase(&shutdown) == ZEROOS_SHUTDOWN_STOP_NEW_WORK,
          "shutdown starts at stop-new-work");
    check(zeroos_shutdown_complete(&shutdown) == 0, "not complete initially");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 3) ==
          ZEROOS_SHUTDOWN_STEP_OK, "phase completes");
    check(zeroos_shutdown_next_phase(&shutdown) == ZEROOS_SHUTDOWN_DRAIN_WORKERS,
          "advances to drain-workers");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 4) ==
          ZEROOS_SHUTDOWN_STEP_AGAIN, "transient retry keeps phase");
    check(zeroos_shutdown_next_phase(&shutdown) == ZEROOS_SHUTDOWN_DRAIN_WORKERS,
          "retry does not advance");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 4) ==
          ZEROOS_SHUTDOWN_STEP_AGAIN, "second retry");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 4) ==
          ZEROOS_SHUTDOWN_STEP_AGAIN, "third retry");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 4) ==
          ZEROOS_SHUTDOWN_STEP_FAIL, "fourth attempt exhausts the budget and escalates");
    check(shutdown.forced == 1 && shutdown.escalations == 1,
          "escalation counted once");
    check(zeroos_shutdown_next_phase(&shutdown) == ZEROOS_SHUTDOWN_DRAIN_WORKERS,
          "escalated phase still current until recorded");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 4) ==
          ZEROOS_SHUTDOWN_STEP_OK, "record escalated phase");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_FAIL, 4) ==
          ZEROOS_SHUTDOWN_STEP_FAIL, "explicit failure escalates");
    check(shutdown.escalations == 1, "second escalation not double counted");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 4) ==
          ZEROOS_SHUTDOWN_STEP_OK, "continue after escalation");
    while (!zeroos_shutdown_complete(&shutdown))
        check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 4) ==
              ZEROOS_SHUTDOWN_STEP_OK, "remaining phase completes");
    check(zeroos_shutdown_next_phase(&shutdown) == ZEROOS_SHUTDOWN_PHASE_COUNT,
          "no phase after completion");
    check(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 4) ==
          ZEROOS_ACCESS_EINVAL, "step past completion rejected");
    check(zeroos_shutdown_step(0, ZEROOS_SHUTDOWN_STEP_OK, 4) ==
          ZEROOS_ACCESS_EINVAL, "NULL shutdown state rejected");
    check(zeroos_shutdown_complete(0) == 0, "NULL state is not complete");
    check(zeroos_shutdown_step(&shutdown, 99, 4) == ZEROOS_ACCESS_EINVAL,
          "invalid outcome rejected");
    check(strcmp(zeroos_shutdown_phase_name(ZEROOS_SHUTDOWN_POWER_OFF),
                 "power-off") == 0, "phase name");
    check(strcmp(zeroos_shutdown_phase_name(99), "unknown") == 0,
          "unknown phase name");

    printf("access-core-test: checks=%d PASS\n", checks);
    return 0;
}
