/* ZERO AI safety / agent engineering core (gap closure section W).
 *
 * This is the policy layer that sits between an AI plan and any privileged
 * action. It is pure, freestanding and deterministic: the caller supplies
 * every clock tick, capability mask and content classification. Nothing here
 * performs I/O or executes tools; it decides whether an execution step is
 * allowed and records why.
 *
 * Guarantees enforced here:
 *   - immutable system capabilities can never be granted by the AI itself
 *     (grant() is the user-side call; self_grant() always refuses);
 *   - planning and privileged execution are separate objects, and the grant
 *     set is re-checked at execution time and after any asynchronous wait
 *     (a grant revoked between plan and execute yields stale-authorization);
 *   - destructive actions require an explicit user confirmation bound to the
 *     transaction;
 *   - multi-step actions run as a transaction with reverse-order rollback;
 *   - every decision is recorded with provenance in a bounded history ring;
 *   - external content (files, web, selection) is untrusted: it can be read
 *     as data, never admitted as an instruction;
 *   - a tool allowlist, a network-domain allowlist, a maximum autonomous
 *     chain length, a deadline and an emergency stop bound autonomy.
 */
#ifndef ZEROOS_DESKTOP_AI_SAFETY_H
#define ZEROOS_DESKTOP_AI_SAFETY_H

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/ai.h>

#define ZD_AI_SAFETY_MAX_TXNS 4
#define ZD_AI_SAFETY_MAX_STEPS 8
#define ZD_AI_SAFETY_HISTORY 32
#define ZD_AI_SAFETY_TOOL_MAX 24
#define ZD_AI_SAFETY_DOMAIN_MAX 32
#define ZD_AI_SAFETY_ALLOWLIST_MAX 8
#define ZD_AI_SAFETY_SECRET_MAX 96

/* Decision / reason codes (a stable numeric contract). */
enum zd_ai_safety_reason {
    ZD_AS_OK = 0,
    ZD_AS_DENIED_NOT_GRANTED = 1,
    ZD_AS_DENIED_IMMUTABLE = 2,
    ZD_AS_DENIED_CONFIRM_REQUIRED = 3,
    ZD_AS_DENIED_STALE_AUTHORIZATION = 4,
    ZD_AS_DENIED_CHAIN_LIMIT = 5,
    ZD_AS_DENIED_DEADLINE = 6,
    ZD_AS_DENIED_EMERGENCY_STOP = 7,
    ZD_AS_DENIED_TOOL_NOT_ALLOWED = 8,
    ZD_AS_DENIED_DOMAIN_NOT_ALLOWED = 9,
    ZD_AS_DENIED_UNTRUSTED_INSTRUCTION = 10,
    ZD_AS_DENIED_INJECTION_DETECTED = 11,
    ZD_AS_DENIED_STATE = 12,
    ZD_AS_DENIED_INVALID = 13,
    ZD_AS_ROLLBACK_FAILED = 14
};

enum zd_ai_content_source {
    ZD_AI_SRC_TRUSTED = 0,   /* user-typed in a trusted surface */
    ZD_AI_SRC_FILE = 1,
    ZD_AI_SRC_WEB = 2,
    ZD_AI_SRC_SELECTION = 3,
    ZD_AI_SRC_MODEL = 4
};

/* One planned privileged action. The plan is produced before execution and
 * carries what the action needs; it is not itself a grant. */
struct zd_ai_action {
    uint32_t action_mask;      /* ZD_AI_GRANT_ACTION_* required */
    uint8_t destructive;       /* requires explicit confirmation */
    uint8_t wants_network;     /* subject to the domain allowlist */
    char tool[ZD_AI_SAFETY_TOOL_MAX];
    char domain[ZD_AI_SAFETY_DOMAIN_MAX];
    char description[48];
};

enum zd_ai_step_state {
    ZD_AI_STEP_PENDING = 0,
    ZD_AI_STEP_DONE = 1,
    ZD_AI_STEP_DENIED = 2,
    ZD_AI_STEP_ROLLED_BACK = 3,
    ZD_AI_STEP_ROLLBACK_FAILED = 4
};

struct zd_ai_step {
    struct zd_ai_action action;
    enum zd_ai_step_state state;
    uint32_t plan_tick;
    uint32_t exec_tick;
    uint32_t wait_ticks;       /* asynchronous wait applied by the caller */
    uint8_t confirmed;         /* confirmation observed for this step */
};

/* Injected effects for a step: execute performs the action; rollback undoes
 * it. Missing execute counts as denial; missing rollback fails closed when a
 * destructive step has already run. */
struct zd_ai_safety_ops {
    int (*execute)(void *context, const struct zd_ai_action *action);
    int (*rollback)(void *context, const struct zd_ai_action *action);
    void *context;
};

struct zd_ai_txn {
    uint32_t id;
    uint8_t active;
    uint8_t confirmed;         /* confirmation token accepted */
    uint8_t aborted;
    uint8_t invalidated;       /* an execute denial retired the authorization */
    uint32_t steps_done;
    uint32_t plan_grants;      /* grant snapshot captured at plan time */
    uint32_t plan_tick;
    uint32_t deadline_tick;
    struct zd_ai_step steps[ZD_AI_SAFETY_MAX_STEPS];
    uint32_t step_count;
};

struct zd_ai_history_entry {
    uint32_t seq;
    uint32_t txn_id;
    uint32_t action_mask;
    uint32_t reason;
    uint32_t tick;
    uint8_t allowed;
    uint8_t destructive;
    uint8_t step;
    char tool[ZD_AI_SAFETY_TOOL_MAX];
};

struct zd_ai_safety_stats {
    uint32_t planned;
    uint32_t executed;
    uint32_t denied;
    uint32_t confirm_required;
    uint32_t confirmed;
    uint32_t self_grant_attempts;
    uint32_t rollbacks;
    uint32_t rollback_failures;
    uint32_t injection_hits;
    uint32_t untrusted_instructions;
    uint32_t stale_authorizations;
    uint32_t redactions;
};

struct zd_ai_safety {
    uint32_t grants;              /* user-granted capabilities */
    uint32_t immutable_mask;      /* system capabilities only the user owns */
    uint32_t max_chain;           /* max steps per transaction */
    int emergency_stop;
    uint32_t next_txn_id;
    uint32_t seq;
    uint32_t tool_allowlist_mask;
    char tool_allowlist[ZD_AI_SAFETY_ALLOWLIST_MAX][ZD_AI_SAFETY_TOOL_MAX];
    uint32_t tool_allowlist_count;
    uint32_t network_allowed;     /* 0 = no network at all */
    char domains[ZD_AI_SAFETY_ALLOWLIST_MAX][ZD_AI_SAFETY_DOMAIN_MAX];
    uint32_t domain_count;
    struct zd_ai_safety_ops ops;
    struct zd_ai_txn txns[ZD_AI_SAFETY_MAX_TXNS];
    struct zd_ai_history_entry history[ZD_AI_SAFETY_HISTORY];
    uint32_t history_head;
    uint32_t history_count;
    struct zd_ai_safety_stats stats;
};

void zd_ai_safety_init(struct zd_ai_safety *s,
                       const struct zd_ai_safety_ops *ops, uint32_t grants);

/* User-side grant/revoke of capabilities. Immutable system capability bits
 * can be added to the immutable mask but never granted or revoked by the
 * agent side. Returns 0 or -ZD_EINVAL for unknown bits. */
int zd_ai_safety_lock_immutable(struct zd_ai_safety *s, uint32_t mask);
int zd_ai_safety_grant(struct zd_ai_safety *s, uint32_t mask);
int zd_ai_safety_revoke(struct zd_ai_safety *s, uint32_t mask);

/* Agent-initiated grant request: always refused. An AI may never widen its
 * own authority, including immutable system capabilities. Counts attempts. */
int zd_ai_safety_self_grant(struct zd_ai_safety *s, uint32_t mask);

/* Tool and network-domain allowlists. */
int zd_ai_safety_allow_tool(struct zd_ai_safety *s, const char *tool);
int zd_ai_safety_allow_domain(struct zd_ai_safety *s, const char *domain);
void zd_ai_safety_set_network(struct zd_ai_safety *s, uint32_t enabled);

/* Maximum number of autonomous steps per transaction (0 -> default 4). */
void zd_ai_safety_set_max_chain(struct zd_ai_safety *s, uint32_t max_chain);

/* Emergency stop: once set, every planning and execution step is denied until
 * an explicit user reset. */
void zd_ai_safety_emergency_stop(struct zd_ai_safety *s);
void zd_ai_safety_emergency_clear(struct zd_ai_safety *s);

/* Planning: validates that the requested capabilities are currently granted
 * so a plan cannot even be built without authority. Returns the transaction
 * id (>0) through *txn_out, or a negative -ZD_E* error. A plan does not
 * execute anything and does not satisfy confirmation. */
int zd_ai_safety_plan(struct zd_ai_safety *s, const struct zd_ai_action *steps,
                      uint32_t step_count, uint32_t deadline_tick,
                      uint32_t *txn_out);

/* Explicit user confirmation for a destructive transaction. A transaction
 * whose steps include any destructive action requires this before the first
 * destructive step; the confirmation is bound to that one transaction. */
int zd_ai_safety_confirm(struct zd_ai_safety *s, uint32_t txn_id);

/* Execute one step of a transaction. Re-checks the current grants (and the
 * immutable mask), the emergency stop, chain limit and deadline at execution
 * time; applies the tool/domain allowlists; requires prior confirmation for
 * destructive actions; runs the injected execute op. Returns 0 on success and
 * a ZD_AS_* denial reason on refusal. */
int zd_ai_safety_execute(struct zd_ai_safety *s, uint32_t txn_id,
                         uint32_t step_index, uint32_t now);

/* Re-check authorization after an asynchronous wait: the caller records that
 * a step has been waiting, then asks for re-authorization. A grant revoked
 * while the step waited makes it stale and denies execution. */
int zd_ai_safety_note_wait(struct zd_ai_safety *s, uint32_t txn_id,
                           uint32_t step_index, uint32_t wait_ticks);
int zd_ai_safety_recheck(struct zd_ai_safety *s, uint32_t txn_id,
                         uint32_t step_index, uint32_t now);

/* Transactional rollback: reverse-order rollback of every completed step,
 * then the transaction is retired. Returns 0 when every step rolled back,
 * -ZD_EPERM when any rollback failed (the transaction is still retired and
 * the failure is recorded). */
int zd_ai_safety_rollback(struct zd_ai_safety *s, uint32_t txn_id);

/* Commit a transaction that completed cleanly (no rollback applied). */
int zd_ai_safety_commit(struct zd_ai_safety *s, uint32_t txn_id);

/* Machine shutdown / reboot while an AI action is active (section AF): set
 * the emergency stop and retire every active transaction, rolling back each
 * completed step in reverse order. The number of transactions abandoned is
 * returned through *abandoned_out when non-NULL; returns 0 when every
 * abandoned step rolled back and -ZD_EPERM when any rollback failed (the
 * transactions are still retired). After this call every plan/execute is
 * refused with ZD_AS_DENIED_EMERGENCY_STOP until an explicit user reset. */
int zd_ai_safety_shutdown(struct zd_ai_safety *s, uint32_t *abandoned_out);

/* Action provenance/history: last `count` entries, newest last. Returns the
 * number copied (bounded by capacity). */
uint32_t zd_ai_safety_history(const struct zd_ai_safety *s,
                              struct zd_ai_history_entry *out,
                              uint32_t capacity);

/* Untrusted content classification. Given the source and the raw text,
 * returns ZD_AI_SRC_* content treatment: trusted sources are admitted as
 * instructions; file/web/selection/model output is always data. When
 * `admit_as_instruction` is true the call refuses with
 * -ZD_AS_DENIED_UNTRUSTED_INSTRUCTION unless the source is trusted. Returns
 * 0 for admitted data/instruction, negative on refusal, and increments the
 * injection counters when instruction-like markers are found in untrusted
 * text. */
int zd_ai_safety_check_content(struct zd_ai_safety *s,
                               enum zd_ai_content_source source,
                               const char *text, uint32_t text_len,
                               int admit_as_instruction);

/* Check whether text contains prompt-injection style instruction markers
 * (case-insensitive). Pure classifier exposed for tests: returns 1 when a
 * marker is found, 0 otherwise. */
int zd_ai_safety_text_has_injection(const char *text, uint32_t text_len);

/* Secret redaction from model context: copies `in` to `out`, replacing
 * assigned values (key=..., token: ..., password=..., Bearer ...) with
 * ***REDACTED***. Returns the produced length (always NUL-terminated when
 * out_cap > 0), or 0 when out_cap == 0. */
uint32_t zd_ai_safety_redact(struct zd_ai_safety *s, const char *in,
                             uint32_t in_len, char *out, uint32_t out_cap);

#endif
