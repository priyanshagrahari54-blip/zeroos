/* QUIC stream ids, flow control and stream states (zquic_flow).  Expected ids
 * and rules come from RFC 9000 sections 2.1, 3, 4.1 and 4.5. */

#include <zeroos/desktop/zquic_flow.h>
#include "test_harness.h"

static void test_stream_ids(void) {
    uint64_t id = 99;
    /* RFC 9000 2.1: client bidi 0, 4, 8; server bidi 1, 5; client uni 2; server uni 3 */
    ZD_CHECK_OK(zquic_stream_id_make(0, 0, 0, &id)); ZD_CHECK(id == 0);
    ZD_CHECK_OK(zquic_stream_id_make(1, 0, 0, &id)); ZD_CHECK(id == 4);
    ZD_CHECK_OK(zquic_stream_id_make(0, 1, 0, &id)); ZD_CHECK(id == 1);
    ZD_CHECK_OK(zquic_stream_id_make(1, 1, 0, &id)); ZD_CHECK(id == 5);
    ZD_CHECK_OK(zquic_stream_id_make(0, 0, 1, &id)); ZD_CHECK(id == 2);
    ZD_CHECK_OK(zquic_stream_id_make(0, 1, 1, &id)); ZD_CHECK(id == 3);
    ZD_CHECK(zquic_stream_is_server(3) && !zquic_stream_is_server(4));
    ZD_CHECK(zquic_stream_is_uni(2) && !zquic_stream_is_uni(0));
    /* 2^62-1 is the largest id: index (2^62-1)>>2 is the last valid index */
    ZD_CHECK_OK(zquic_stream_id_make(ZQUIC_STREAM_ID_MAX >> 2, 1, 1, &id));
    ZD_CHECK(id == ZQUIC_STREAM_ID_MAX);
    ZD_CHECK_ERR(zquic_stream_id_make((ZQUIC_STREAM_ID_MAX >> 2) + 1, 0, 0, &id), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zquic_stream_id_make(0, 0, 0, NULL), ZD_EINVAL);
}

static void test_tx_credit(void) {
    struct zquic_tx_credit t;
    zquic_tx_credit_init(&t, 100);
    ZD_CHECK_OK(zquic_tx_consume(&t, 60));
    ZD_CHECK_OK(zquic_tx_consume(&t, 40));
    ZD_CHECK(t.sent == 100 && !t.blocked);
    /* past the limit: refused, blocked is set (DATA_BLOCKED is due), nothing sent */
    ZD_CHECK_ERR(zquic_tx_consume(&t, 1), ZD_EAGAIN);
    ZD_CHECK(t.blocked && t.sent == 100);
    /* a lower limit from the peer is ignored; a higher one unblocks */
    ZD_CHECK(zquic_tx_raise(&t, 50) == 0 && t.limit == 100);
    ZD_CHECK(zquic_tx_raise(&t, 150) == 1 && t.limit == 150 && !t.blocked);
    ZD_CHECK_OK(zquic_tx_consume(&t, 50));
    ZD_CHECK_ERR(zquic_tx_consume(NULL, 1), ZD_EINVAL);
}

static void test_rx_credit(void) {
    struct zquic_rx_credit r;
    uint64_t lim = 0;
    zquic_rx_credit_init(&r, 100);
    ZD_CHECK_OK(zquic_rx_on_data(&r, 100));
    ZD_CHECK(r.highest == 100);
    /* beyond the advertised limit: FLOW_CONTROL_ERROR */
    ZD_CHECK_ERR(zquic_rx_on_data(&r, 101), ZD_EOVERFLOW);
    /* reading 40 leaves the limit alone; reading 60 more (100 total, half the
     * window used up) widens it to consumed + window */
    ZD_CHECK(zquic_rx_on_read(&r, 40, &lim) == 0);
    ZD_CHECK(zquic_rx_on_read(&r, 100, &lim) == 1 && lim == 200 && r.limit == 200);
    ZD_CHECK_OK(zquic_rx_on_data(&r, 200));
    /* reads cannot go past what arrived */
    ZD_CHECK(zquic_rx_on_read(&r, 300, &lim) == 0 && r.consumed == 100);
}

static void test_send_states(void) {
    struct zquic_send_stream s;
    zquic_send_init(&s);
    ZD_CHECK(s.state == ZQS_READY);
    ZD_CHECK_ERR(zquic_send_acked(&s), ZD_ESTATE);
    ZD_CHECK_OK(zquic_send_data(&s));
    ZD_CHECK_OK(zquic_send_fin(&s));
    ZD_CHECK_ERR(zquic_send_data(&s), ZD_ESTATE);
    ZD_CHECK_ERR(zquic_send_reset(&s), ZD_ESTATE);
    ZD_CHECK_OK(zquic_send_acked(&s));
    ZD_CHECK(s.state == ZQS_DATA_RECVD);
    /* reset path */
    zquic_send_init(&s);
    ZD_CHECK_OK(zquic_send_reset(&s));
    ZD_CHECK_OK(zquic_send_reset_acked(&s));
    ZD_CHECK(s.state == ZQS_RESET_RECVD);
    ZD_CHECK_ERR(zquic_send_reset_acked(&s), ZD_ESTATE);
}

static void test_recv_states(void) {
    struct zquic_recv_stream s;
    zquic_recv_init(&s);
    ZD_CHECK_OK(zquic_recv_data(&s, 5));
    ZD_CHECK_OK(zquic_recv_data(&s, 10));
    /* FIN with final size 8 conflicts with data already seen up to 10 */
    ZD_CHECK_ERR(zquic_recv_fin(&s, 8), ZD_EOVERFLOW);
    ZD_CHECK_OK(zquic_recv_fin(&s, 12));
    ZD_CHECK(s.state == ZQR_SIZE_KNOWN && s.final_size == 12);
    /* a different final size later is FINAL_SIZE_ERROR; data past it too */
    ZD_CHECK_ERR(zquic_recv_fin(&s, 13), ZD_EOVERFLOW);
    ZD_CHECK_ERR(zquic_recv_data(&s, 13), ZD_EOVERFLOW);
    /* not complete until the bytes up to the final size are in */
    ZD_CHECK_ERR(zquic_recv_all_data(&s), ZD_ESTATE);
    ZD_CHECK_OK(zquic_recv_data(&s, 12));
    ZD_CHECK_OK(zquic_recv_all_data(&s));
    ZD_CHECK_OK(zquic_recv_read_all(&s));
    ZD_CHECK(s.state == ZQR_DATA_READ);
    /* reset path: after RESET_RECVD, data is discarded and FIN is refused */
    zquic_recv_init(&s);
    ZD_CHECK_OK(zquic_recv_reset(&s));
    ZD_CHECK_OK(zquic_recv_data(&s, 1000));
    ZD_CHECK_ERR(zquic_recv_fin(&s, 1), ZD_ESTATE);
    ZD_CHECK_OK(zquic_recv_reset_read(&s));
    ZD_CHECK(s.state == ZQR_RESET_READ);
}

void zd_test_zquic_flow_suite(void) {
    ZD_RUN(test_stream_ids);
    ZD_RUN(test_tx_credit);
    ZD_RUN(test_rx_credit);
    ZD_RUN(test_send_states);
    ZD_RUN(test_recv_states);
}
