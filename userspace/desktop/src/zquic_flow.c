#include <zeroos/desktop/zquic_flow.h>

int zquic_stream_id_make(uint64_t index, int server, int uni, uint64_t *id) {
    uint64_t v;
    if (!id)
        return -ZD_EINVAL;
    if (index > (ZQUIC_STREAM_ID_MAX >> 2))
        return -ZD_EOVERFLOW;
    v = (index << 2) | (uint64_t)(server ? ZQUIC_STREAM_SERVER : 0) | (uint64_t)(uni ? ZQUIC_STREAM_UNI : 0);
    *id = v;
    return 0;
}

int zquic_stream_is_server(uint64_t id) {
    return (int)(id & ZQUIC_STREAM_SERVER);
}

int zquic_stream_is_uni(uint64_t id) {
    return (int)((id & ZQUIC_STREAM_UNI) != 0);
}

void zquic_tx_credit_init(struct zquic_tx_credit *t, uint64_t limit) {
    t->limit = limit;
    t->sent = 0;
    t->blocked = 0;
}

int zquic_tx_consume(struct zquic_tx_credit *t, uint64_t n) {
    if (!t)
        return -ZD_EINVAL;
    if (n > t->limit - t->sent) {
        t->blocked = 1;
        return -ZD_EAGAIN;
    }
    t->sent += n;
    return 0;
}

int zquic_tx_raise(struct zquic_tx_credit *t, uint64_t limit) {
    if (!t || limit <= t->limit)
        return 0;
    t->limit = limit;
    t->blocked = 0;
    return 1;
}

void zquic_rx_credit_init(struct zquic_rx_credit *r, uint64_t window) {
    r->window = window;
    r->limit = window;
    r->highest = 0;
    r->consumed = 0;
}

int zquic_rx_on_data(struct zquic_rx_credit *r, uint64_t end) {
    if (!r)
        return -ZD_EINVAL;
    if (end > r->limit)
        return -ZD_EOVERFLOW;
    if (end > r->highest)
        r->highest = end;
    return 0;
}

int zquic_rx_on_read(struct zquic_rx_credit *r, uint64_t total, uint64_t *new_limit) {
    if (!r || !new_limit || total > r->highest)
        return 0;
    if (total > r->consumed)
        r->consumed = total;
    /* widen once half the window is used, so updates stay rare */
    if (r->limit - r->consumed <= r->window / 2) {
        r->limit = r->consumed + r->window;
        *new_limit = r->limit;
        return 1;
    }
    return 0;
}

void zquic_send_init(struct zquic_send_stream *s) {
    s->state = ZQS_READY;
}

int zquic_send_data(struct zquic_send_stream *s) {
    if (s->state != ZQS_READY && s->state != ZQS_SEND)
        return -ZD_ESTATE;
    s->state = ZQS_SEND;
    return 0;
}

int zquic_send_fin(struct zquic_send_stream *s) {
    if (s->state != ZQS_SEND && s->state != ZQS_READY)
        return -ZD_ESTATE;
    s->state = ZQS_DATA_SENT;
    return 0;
}

int zquic_send_acked(struct zquic_send_stream *s) {
    if (s->state != ZQS_DATA_SENT)
        return -ZD_ESTATE;
    s->state = ZQS_DATA_RECVD;
    return 0;
}

int zquic_send_reset(struct zquic_send_stream *s) {
    if (s->state != ZQS_READY && s->state != ZQS_SEND)
        return -ZD_ESTATE;
    s->state = ZQS_RESET_SENT;
    return 0;
}

int zquic_send_reset_acked(struct zquic_send_stream *s) {
    if (s->state != ZQS_RESET_SENT)
        return -ZD_ESTATE;
    s->state = ZQS_RESET_RECVD;
    return 0;
}

void zquic_recv_init(struct zquic_recv_stream *s) {
    s->state = ZQR_RECV;
    s->final_known = 0;
    s->final_size = 0;
    s->highest = 0;
}

int zquic_recv_data(struct zquic_recv_stream *s, uint64_t end) {
    if (s->state == ZQR_RESET_RECVD || s->state == ZQR_RESET_READ)
        return 0; /* data after a reset is discarded */
    if (s->final_known && end > s->final_size)
        return -ZD_EOVERFLOW;
    if (end > s->highest)
        s->highest = end;
    return 0;
}

int zquic_recv_fin(struct zquic_recv_stream *s, uint64_t final_size) {
    if (s->state == ZQR_RESET_RECVD || s->state == ZQR_RESET_READ)
        return -ZD_ESTATE;
    if (s->final_known && final_size != s->final_size)
        return -ZD_EOVERFLOW;
    if (s->highest > final_size)
        return -ZD_EOVERFLOW;
    s->final_known = 1;
    s->final_size = final_size;
    if (s->state == ZQR_RECV)
        s->state = ZQR_SIZE_KNOWN;
    return 0;
}

int zquic_recv_all_data(struct zquic_recv_stream *s) {
    if (s->state != ZQR_SIZE_KNOWN || s->highest != s->final_size)
        return -ZD_ESTATE;
    s->state = ZQR_DATA_RECVD;
    return 0;
}

int zquic_recv_read_all(struct zquic_recv_stream *s) {
    if (s->state != ZQR_DATA_RECVD)
        return -ZD_ESTATE;
    s->state = ZQR_DATA_READ;
    return 0;
}

int zquic_recv_reset(struct zquic_recv_stream *s) {
    if (s->state != ZQR_RECV && s->state != ZQR_SIZE_KNOWN)
        return -ZD_ESTATE;
    s->state = ZQR_RESET_RECVD;
    return 0;
}

int zquic_recv_reset_read(struct zquic_recv_stream *s) {
    if (s->state != ZQR_RESET_RECVD)
        return -ZD_ESTATE;
    s->state = ZQR_RESET_READ;
    return 0;
}
