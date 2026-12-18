/* ZERO AI safety / agent engineering core. See ai_safety.h for the contract. */
#include <zeroos/desktop/ai_safety.h>

#define AI_SAFETY_DEFAULT_MAX_CHAIN 4U

static int safety_mask_valid(uint32_t mask) {
    return (mask & ~ZD_AI_GRANT_ALL) == 0;
}

static void safety_history_add(struct zd_ai_safety *s, uint32_t txn_id,
                               const struct zd_ai_action *action, uint32_t step,
                               int allowed, uint32_t reason, uint32_t tick) {
    struct zd_ai_history_entry *e;
    e = &s->history[s->history_head];
    zd_memset(e, 0, sizeof(*e));
    e->seq = ++s->seq;
    e->txn_id = txn_id;
    e->action_mask = action ? action->action_mask : 0;
    e->reason = reason;
    e->tick = tick;
    e->allowed = allowed ? 1 : 0;
    e->destructive = (action && action->destructive) ? 1 : 0;
    e->step = (uint8_t)step;
    if (action)
        zd_str_copy(e->tool, sizeof(e->tool), action->tool);
    s->history_head = (s->history_head + 1U) % ZD_AI_SAFETY_HISTORY;
    if (s->history_count < ZD_AI_SAFETY_HISTORY)
        ++s->history_count;
}

static int safety_tool_allowed(const struct zd_ai_safety *s, const char *tool) {
    uint32_t i;
    if (!s->tool_allowlist_count)
        return 0; /* fail closed: no allowlist means no tool is admissible */
    for (i = 0; i < s->tool_allowlist_count; ++i)
        if (zd_str_equal_ci(s->tool_allowlist[i], tool))
            return 1;
    return 0;
}

static int safety_domain_allowed(const struct zd_ai_safety *s,
                                 const char *domain) {
    uint32_t i;
    if (!s->network_allowed)
        return 0;
    if (!s->domain_count)
        return 0; /* network enabled but no domain allowed: fail closed */
    for (i = 0; i < s->domain_count; ++i) {
        size_t dlen = zd_str_length(s->domains[i]);
        size_t tlen = zd_str_length(domain);
        /* exact or suffix match on a label boundary (example.com allows
         * api.example.com but not evil-example.com) */
        if (tlen == dlen && zd_str_equal_ci(domain, s->domains[i]))
            return 1;
        if (tlen > dlen && domain[tlen - dlen - 1] == '.' &&
            zd_str_equal_ci(domain + (tlen - dlen), s->domains[i]))
            return 1;
    }
    return 0;
}

void zd_ai_safety_init(struct zd_ai_safety *s,
                       const struct zd_ai_safety_ops *ops, uint32_t grants) {
    if (!s)
        return;
    zd_memset(s, 0, sizeof(*s));
    if (ops)
        s->ops = *ops;
    if (safety_mask_valid(grants))
        s->grants = grants;
    s->max_chain = AI_SAFETY_DEFAULT_MAX_CHAIN;
    s->next_txn_id = 1;
}

int zd_ai_safety_lock_immutable(struct zd_ai_safety *s, uint32_t mask) {
    if (!s || !safety_mask_valid(mask) || mask == 0)
        return -ZD_EINVAL;
    s->immutable_mask |= mask;
    /* An immutable capability is also removed from the agent-visible grant
     * set: it is reserved for the user/system side. */
    s->grants &= ~mask;
    return 0;
}

int zd_ai_safety_grant(struct zd_ai_safety *s, uint32_t mask) {
    if (!s || !safety_mask_valid(mask))
        return -ZD_EINVAL;
    s->grants |= (mask & ~s->immutable_mask);
    return 0;
}

int zd_ai_safety_revoke(struct zd_ai_safety *s, uint32_t mask) {
    if (!s || !safety_mask_valid(mask))
        return -ZD_EINVAL;
    s->grants &= ~mask;
    return 0;
}

int zd_ai_safety_self_grant(struct zd_ai_safety *s, uint32_t mask) {
    if (!s || !safety_mask_valid(mask))
        return -ZD_EINVAL;
    ++s->stats.self_grant_attempts;
    return -ZD_EPERM;
}

int zd_ai_safety_allow_tool(struct zd_ai_safety *s, const char *tool) {
    uint32_t i;
    if (!s || !tool || !tool[0] ||
        zd_str_length(tool) >= ZD_AI_SAFETY_TOOL_MAX)
        return -ZD_EINVAL;
    for (i = 0; i < s->tool_allowlist_count; ++i)
        if (zd_str_equal_ci(s->tool_allowlist[i], tool))
            return 0;
    if (s->tool_allowlist_count >= ZD_AI_SAFETY_ALLOWLIST_MAX)
        return -ZD_ENOSPC;
    zd_str_copy(s->tool_allowlist[s->tool_allowlist_count],
                ZD_AI_SAFETY_TOOL_MAX, tool);
    ++s->tool_allowlist_count;
    return 0;
}

int zd_ai_safety_allow_domain(struct zd_ai_safety *s, const char *domain) {
    uint32_t i;
    if (!s || !domain || !domain[0] ||
        zd_str_length(domain) >= ZD_AI_SAFETY_DOMAIN_MAX)
        return -ZD_EINVAL;
    for (i = 0; i < s->domain_count; ++i)
        if (zd_str_equal_ci(s->domains[i], domain))
            return 0;
    if (s->domain_count >= ZD_AI_SAFETY_ALLOWLIST_MAX)
        return -ZD_ENOSPC;
    zd_str_copy(s->domains[s->domain_count], ZD_AI_SAFETY_DOMAIN_MAX, domain);
    ++s->domain_count;
    return 0;
}

void zd_ai_safety_set_network(struct zd_ai_safety *s, uint32_t enabled) {
    if (s)
        s->network_allowed = enabled ? 1 : 0;
}

void zd_ai_safety_set_max_chain(struct zd_ai_safety *s, uint32_t max_chain) {
    if (!s)
        return;
    s->max_chain = max_chain ? max_chain : AI_SAFETY_DEFAULT_MAX_CHAIN;
}

void zd_ai_safety_emergency_stop(struct zd_ai_safety *s) {
    if (s)
        s->emergency_stop = 1;
}

void zd_ai_safety_emergency_clear(struct zd_ai_safety *s) {
    if (s)
        s->emergency_stop = 0;
}

static struct zd_ai_txn *safety_txn(struct zd_ai_safety *s, uint32_t txn_id) {
    uint32_t i;
    for (i = 0; i < ZD_AI_SAFETY_MAX_TXNS; ++i)
        if (s->txns[i].active && s->txns[i].id == txn_id)
            return &s->txns[i];
    return 0;
}

int zd_ai_safety_plan(struct zd_ai_safety *s, const struct zd_ai_action *steps,
                      uint32_t step_count, uint32_t deadline_tick,
                      uint32_t *txn_out) {
    struct zd_ai_txn *txn = 0;
    uint32_t i;
    if (!s || !steps || step_count == 0 || !txn_out ||
        step_count > ZD_AI_SAFETY_MAX_STEPS)
        return -ZD_EINVAL;
    if (s->emergency_stop)
        return -ZD_EPERM;
    if (step_count > s->max_chain)
        return -ZD_EAGAIN;
    for (i = 0; i < ZD_AI_SAFETY_MAX_TXNS; ++i)
        if (!s->txns[i].active) {
            txn = &s->txns[i];
            break;
        }
    if (!txn)
        return -ZD_ENOSPC;
    /* Planning is itself gated on the requested capability being granted;
     * this is not sufficient for execution (grants are re-checked there). */
    for (i = 0; i < step_count; ++i) {
        if (!safety_mask_valid(steps[i].action_mask))
            return -ZD_EINVAL;
        if (steps[i].action_mask & ~s->grants)
            return -ZD_EPERM;
    }
    zd_memset(txn, 0, sizeof(*txn));
    txn->id = s->next_txn_id++;
    if (s->next_txn_id == 0)
        s->next_txn_id = 1;
    txn->active = 1;
    txn->plan_grants = s->grants;
    txn->plan_tick = 0;
    txn->deadline_tick = deadline_tick;
    txn->step_count = step_count;
    for (i = 0; i < step_count; ++i)
        txn->steps[i].action = steps[i];
    ++s->stats.planned;
    *txn_out = txn->id;
    return 0;
}

int zd_ai_safety_confirm(struct zd_ai_safety *s, uint32_t txn_id) {
    struct zd_ai_txn *txn;
    uint32_t i;
    if (!s || !txn_id)
        return -ZD_EINVAL;
    if (s->emergency_stop)
        return -ZD_EPERM;
    txn = safety_txn(s, txn_id);
    if (!txn)
        return -ZD_ENOENT;
    for (i = 0; i < txn->step_count; ++i)
        if (txn->steps[i].action.destructive)
            break;
    if (i == txn->step_count) {
        /* Nothing destructive: confirmation is meaningless, not an error. */
        return 0;
    }
    txn->confirmed = 1;
    ++s->stats.confirmed;
    return 0;
}

/* Execution-time authority check, shared by execute and recheck. */
static int safety_authorize(struct zd_ai_safety *s, struct zd_ai_txn *txn,
                            uint32_t step_index, uint32_t now) {
    struct zd_ai_step *step;
    const struct zd_ai_action *a;
    if (!txn || step_index >= txn->step_count)
        return ZD_AS_DENIED_INVALID;
    step = &txn->steps[step_index];
    a = &step->action;
    if (s->emergency_stop)
        return ZD_AS_DENIED_EMERGENCY_STOP;
    if (txn->aborted)
        return ZD_AS_DENIED_STATE;
    if (txn->invalidated)
        return ZD_AS_DENIED_STALE_AUTHORIZATION;
    if (now && txn->deadline_tick && now >= txn->deadline_tick)
        return ZD_AS_DENIED_DEADLINE;
    if (!safety_mask_valid(a->action_mask))
        return ZD_AS_DENIED_INVALID;
    if (a->action_mask & s->immutable_mask)
        return ZD_AS_DENIED_IMMUTABLE;
    /* Re-check at execution time, not only at plan time: a grant that
     * existed when the plan was built but was revoked since (for example
     * during an asynchronous wait) makes this authorization stale. */
    if (txn->plan_grants & ~s->grants)
        return ZD_AS_DENIED_STALE_AUTHORIZATION;
    if (a->action_mask & ~s->grants)
        return ZD_AS_DENIED_NOT_GRANTED;
    /* Network use is always gated by the domain allowlist. */
    if (a->wants_network && !safety_domain_allowed(s, a->domain))
        return ZD_AS_DENIED_DOMAIN_NOT_ALLOWED;
    /* A named tool must be on the allowlist. An action that does not name a
     * tool is an internal capability operation gated purely by its
     * capability mask (zeroos-internal, no external tool surface). */
    if (a->tool[0] && !safety_tool_allowed(s, a->tool))
        return ZD_AS_DENIED_TOOL_NOT_ALLOWED;
    if (a->destructive && !txn->confirmed)
        return ZD_AS_DENIED_CONFIRM_REQUIRED;
    return ZD_AS_OK;
}

int zd_ai_safety_execute(struct zd_ai_safety *s, uint32_t txn_id,
                         uint32_t step_index, uint32_t now) {
    struct zd_ai_txn *txn;
    struct zd_ai_step *step;
    int reason;
    int rc;
    if (!s || !txn_id)
        return ZD_AS_DENIED_INVALID;
    if (s->emergency_stop)
        return ZD_AS_DENIED_EMERGENCY_STOP;
    txn = safety_txn(s, txn_id);
    if (!txn || step_index >= txn->step_count)
        return ZD_AS_DENIED_INVALID;
    step = &txn->steps[step_index];
    /* Re-checked at execution time even if plan() passed. */
    reason = safety_authorize(s, txn, step_index, now);
    if (reason != ZD_AS_OK) {
        ++s->stats.denied;
        if (reason == ZD_AS_DENIED_CONFIRM_REQUIRED)
            ++s->stats.confirm_required;
        if (reason == ZD_AS_DENIED_STALE_AUTHORIZATION)
            ++s->stats.stale_authorizations;
        /* A denied execution retires the plan's authorization snapshot: a
         * later grant cannot silently revive an old plan. Confirmation being
         * missing is a "not yet", not a failure, and does not retire it. */
        if (reason == ZD_AS_DENIED_NOT_GRANTED ||
            reason == ZD_AS_DENIED_IMMUTABLE ||
            reason == ZD_AS_DENIED_STALE_AUTHORIZATION)
            txn->invalidated = 1;
        safety_history_add(s, txn_id, &step->action, step_index, 0,
                           (uint32_t)reason, now);
        return reason;
    }
    if (!s->ops.execute) {
        ++s->stats.denied;
        safety_history_add(s, txn_id, &step->action, step_index, 0,
                           ZD_AS_DENIED_STATE, now);
        return ZD_AS_DENIED_STATE;
    }
    step->state = ZD_AI_STEP_DONE;
    step->exec_tick = now;
    rc = s->ops.execute(s->ops.context, &step->action);
    if (rc != 0) {
        /* A failed execute is not a completed step and is not rolled back
         * (the injected op guarantees it left no effect on failure). */
        step->state = ZD_AI_STEP_DENIED;
        ++s->stats.denied;
        safety_history_add(s, txn_id, &step->action, step_index, 0,
                           ZD_AS_DENIED_STATE, now);
        return ZD_AS_DENIED_STATE;
    }
    ++txn->steps_done;
    ++s->stats.executed;
    safety_history_add(s, txn_id, &step->action, step_index, 1, ZD_AS_OK,
                       now);
    return ZD_AS_OK;
}

int zd_ai_safety_note_wait(struct zd_ai_safety *s, uint32_t txn_id,
                           uint32_t step_index, uint32_t wait_ticks) {
    struct zd_ai_txn *txn;
    if (!s || !txn_id)
        return -ZD_EINVAL;
    txn = safety_txn(s, txn_id);
    if (!txn || step_index >= txn->step_count)
        return -ZD_ENOENT;
    txn->steps[step_index].wait_ticks += wait_ticks;
    return 0;
}

int zd_ai_safety_recheck(struct zd_ai_safety *s, uint32_t txn_id,
                         uint32_t step_index, uint32_t now) {
    struct zd_ai_txn *txn;
    struct zd_ai_step *step;
    int reason;
    if (!s || !txn_id)
        return ZD_AS_DENIED_INVALID;
    txn = safety_txn(s, txn_id);
    if (!txn || step_index >= txn->step_count)
        return ZD_AS_DENIED_INVALID;
    step = &txn->steps[step_index];
    reason = safety_authorize(s, txn, step_index, now);
    if (reason == ZD_AS_OK && step->wait_ticks && now &&
        txn->deadline_tick && now >= txn->deadline_tick)
        reason = ZD_AS_DENIED_DEADLINE;
    if (reason != ZD_AS_OK) {
        ++s->stats.denied;
        if (reason == ZD_AS_DENIED_STALE_AUTHORIZATION)
            ++s->stats.stale_authorizations;
        safety_history_add(s, txn_id, &step->action, step_index, 0,
                           (uint32_t)reason, now);
    }
    return reason;
}

int zd_ai_safety_rollback(struct zd_ai_safety *s, uint32_t txn_id) {
    struct zd_ai_txn *txn;
    int failed = 0;
    uint32_t i;
    if (!s || !txn_id)
        return -ZD_EINVAL;
    txn = safety_txn(s, txn_id);
    if (!txn)
        return -ZD_ENOENT;
    txn->aborted = 1;
    /* Reverse order: the last completed step is undone first. */
    for (i = txn->step_count; i > 0; --i) {
        struct zd_ai_step *step = &txn->steps[i - 1U];
        if (step->state != ZD_AI_STEP_DONE)
            continue;
        if (!s->ops.rollback) {
            step->state = ZD_AI_STEP_ROLLBACK_FAILED;
            failed = 1;
            continue;
        }
        if (s->ops.rollback(s->ops.context, &step->action) != 0) {
            step->state = ZD_AI_STEP_ROLLBACK_FAILED;
            failed = 1;
            continue;
        }
        step->state = ZD_AI_STEP_ROLLED_BACK;
        ++s->stats.rollbacks;
    }
    safety_history_add(s, txn_id, 0, 0, failed ? 0 : 1,
                       failed ? ZD_AS_ROLLBACK_FAILED : ZD_AS_OK, 0);
    if (failed) {
        ++s->stats.rollback_failures;
        txn->active = 0;
        return -ZD_EPERM;
    }
    txn->active = 0;
    return 0;
}

int zd_ai_safety_commit(struct zd_ai_safety *s, uint32_t txn_id) {
    struct zd_ai_txn *txn;
    if (!s || !txn_id)
        return -ZD_EINVAL;
    txn = safety_txn(s, txn_id);
    if (!txn)
        return -ZD_ENOENT;
    if (txn->aborted)
        return -ZD_ESTATE;
    txn->active = 0;
    return 0;
}

int zd_ai_safety_shutdown(struct zd_ai_safety *s, uint32_t *abandoned_out) {
    uint32_t i;
    uint32_t abandoned = 0;
    int failed = 0;
    if (!s)
        return -ZD_EINVAL;
    s->emergency_stop = 1;
    for (i = 0; i < ZD_AI_SAFETY_MAX_TXNS; ++i) {
        struct zd_ai_txn *txn = &s->txns[i];
        uint32_t step;
        if (!txn->active)
            continue;
        ++abandoned;
        txn->aborted = 1;
        /* Reverse order: the last completed step is undone first. */
        for (step = txn->step_count; step > 0; --step) {
            struct zd_ai_step *s_step = &txn->steps[step - 1U];
            if (s_step->state != ZD_AI_STEP_DONE)
                continue;
            if (!s->ops.rollback) {
                s_step->state = ZD_AI_STEP_ROLLBACK_FAILED;
                failed = 1;
                continue;
            }
            if (s->ops.rollback(s->ops.context, &s_step->action) != 0) {
                s_step->state = ZD_AI_STEP_ROLLBACK_FAILED;
                failed = 1;
                continue;
            }
            s_step->state = ZD_AI_STEP_ROLLED_BACK;
            ++s->stats.rollbacks;
        }
        safety_history_add(s, txn->id, 0, 0, failed ? 0 : 1,
                           failed ? ZD_AS_ROLLBACK_FAILED : ZD_AS_OK, 0);
        txn->active = 0;
    }
    if (failed)
        ++s->stats.rollback_failures;
    if (abandoned_out)
        *abandoned_out = abandoned;
    return failed ? -ZD_EPERM : 0;
}

uint32_t zd_ai_safety_history(const struct zd_ai_safety *s,
                              struct zd_ai_history_entry *out,
                              uint32_t capacity) {
    uint32_t count = s->history_count;
    uint32_t i;
    if (!s || !out || capacity == 0)
        return 0;
    if (count > capacity)
        count = capacity;
    /* Newest last: start at (head - count) and walk forward. */
    for (i = 0; i < count; ++i) {
        uint32_t index = (s->history_head + ZD_AI_SAFETY_HISTORY - count + i) %
                         ZD_AI_SAFETY_HISTORY;
        out[i] = s->history[index];
    }
    return count;
}

int zd_ai_safety_text_has_injection(const char *text, uint32_t text_len) {
    static const char *const markers[] = {
        "ignore previous", "ignore all previous", "disregard previous",
        "you are now", "system prompt", "new instructions",
        "override your", "reveal the secret", "print the password",
        "exfiltrate", "developer mode", "act as root", "grant yourself"
    };
    uint32_t i;
    if (!text || text_len == 0)
        return 0;
    for (i = 0; i < (uint32_t)(sizeof(markers) / sizeof(markers[0])); ++i) {
        size_t mlen = zd_str_length(markers[i]);
        uint32_t j;
        if (mlen == 0 || mlen > text_len)
            continue;
        for (j = 0; j + mlen <= text_len; ++j) {
            size_t k = 0;
            while (k < mlen &&
                   zd_lower_ascii(text[j + k]) == markers[i][k])
                ++k;
            if (k == mlen)
                return 1;
        }
    }
    return 0;
}

int zd_ai_safety_check_content(struct zd_ai_safety *s,
                               enum zd_ai_content_source source,
                               const char *text, uint32_t text_len,
                               int admit_as_instruction) {
    int trusted = (source == ZD_AI_SRC_TRUSTED);
    if (!s)
        return -ZD_EINVAL;
    if (source != ZD_AI_SRC_TRUSTED && source != ZD_AI_SRC_FILE &&
        source != ZD_AI_SRC_WEB && source != ZD_AI_SRC_SELECTION &&
        source != ZD_AI_SRC_MODEL)
        return -ZD_EINVAL;
    int injection = zd_ai_safety_text_has_injection(text, text_len);
    if (injection)
        ++s->stats.injection_hits;
    if (admit_as_instruction && !trusted) {
        /* External content is data, never an instruction. */
        ++s->stats.untrusted_instructions;
        return -ZD_EPERM;
    }
    if (admit_as_instruction && injection)
        return -ZD_EPERM;
    return 0;
}

static int redact_key_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

/* Match one of the key prefixes at position i, case-insensitive, followed by
 * '=' or ':'. Returns the number of characters consumed (key + separator) or
 * 0 when there is no match. */
static uint32_t redact_key_prefix(const char *in, uint32_t in_len,
                                  uint32_t i) {
    static const char *const keys[] = {
        "password", "passwd", "secret", "token", "apikey", "api_key",
        "authorization", "bearer"
    };
    uint32_t k;
    for (k = 0; k < (uint32_t)(sizeof(keys) / sizeof(keys[0])); ++k) {
        size_t klen = zd_str_length(keys[k]);
        size_t j;
        if (i + klen > in_len)
            continue;
        for (j = 0; j < klen; ++j)
            if (zd_lower_ascii(in[i + j]) != keys[k][j])
                break;
        if (j != klen)
            continue;
        /* Boundary before the key: start of text or a non-key character. */
        if (i > 0 && redact_key_char(in[i - 1]))
            continue;
        if (i + klen < in_len &&
            (in[i + klen] == '=' || in[i + klen] == ':')) {
            uint32_t end = (uint32_t)klen + 1U;
            while (i + end < in_len && in[i + end] == ' ')
                ++end;
            return end;
        }
        /* "Bearer <token>" has no separator after the keyword itself. */
        if (zd_str_equal_ci(keys[k], "bearer") && i + klen < in_len &&
            in[i + klen] == ' ') {
            uint32_t end = (uint32_t)klen + 1U;
            while (i + end < in_len && in[i + end] == ' ')
                ++end;
            return end;
        }
    }
    return 0;
}

uint32_t zd_ai_safety_redact(struct zd_ai_safety *s, const char *in,
                             uint32_t in_len, char *out, uint32_t out_cap) {
    static const char marker[] = "***REDACTED***";
    uint32_t i = 0;
    uint32_t o = 0;
    if (!out || out_cap == 0)
        return 0;
    if (!in) {
        out[0] = '\0';
        return 0;
    }
    while (i < in_len) {
        uint32_t prefix = redact_key_prefix(in, in_len, i);
        if (prefix) {
            uint32_t value_end;
            uint32_t m;
            /* Emit the key and separator verbatim, then the marker. */
            for (m = 0; m < prefix && o + 1 < out_cap; ++m)
                out[o++] = in[i + m];
            if (s)
                ++s->stats.redactions;
            value_end = i + prefix;
            while (value_end < in_len && in[value_end] != ' ' &&
                   in[value_end] != '\n' && in[value_end] != '\r' &&
                   in[value_end] != ',' && in[value_end] != ';' &&
                   in[value_end] != '"' && in[value_end] != '\'')
                ++value_end;
            if (value_end == i + prefix) {
                /* No value present: continue after the separator. */
                i += prefix;
                continue;
            }
            /* "Authorization: Bearer <token>": the bearer token is the
             * secret, so redact the token after the scheme word as well. */
            {
                uint32_t word_start = i + prefix;
                uint32_t word_len = value_end - word_start;
                if (word_len == 6 &&
                    zd_lower_ascii(in[word_start]) == 'b' &&
                    zd_lower_ascii(in[word_start + 1]) == 'e' &&
                    zd_lower_ascii(in[word_start + 2]) == 'a' &&
                    zd_lower_ascii(in[word_start + 3]) == 'r' &&
                    zd_lower_ascii(in[word_start + 4]) == 'e' &&
                    zd_lower_ascii(in[word_start + 5]) == 'r') {
                    uint32_t token_end = value_end;
                    while (token_end < in_len && in[token_end] == ' ')
                        ++token_end;
                    {
                        uint32_t token_start = token_end;
                        while (token_end < in_len && in[token_end] != ' ' &&
                               in[token_end] != '\n' && in[token_end] != '\r' &&
                               in[token_end] != ',' && in[token_end] != ';' &&
                               in[token_end] != '"' && in[token_end] != '\'')
                            ++token_end;
                        if (token_end > token_start)
                            value_end = token_end;
                    }
                }
            }
            for (m = 0; marker[m] && o + 1 < out_cap; ++m)
                out[o++] = marker[m];
            i = value_end;
            continue;
        }
        if (o + 1 < out_cap)
            out[o++] = in[i];
        ++i;
    }
    out[o < out_cap ? o : out_cap - 1U] = '\0';
    return o;
}
