#include <stdint.h>
#include <stdio.h>
#include "storage/block_health.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

#define ONLINE 0U
#define RESETTING 1U
#define FAILED 2U
#define GONE 3U
#define POWERED_OFF 4U

int main(void) {
    /* --- media error classification: transient vs permanent vs gone. --- */
    CHECK(block_health_classify(0, ONLINE)==BLOCK_ERR_NONE);
    CHECK(block_health_classify(-SE_IO, ONLINE)==BLOCK_ERR_TRANSIENT);
    CHECK(block_health_classify(-SE_TIMEDOUT, ONLINE)==BLOCK_ERR_TRANSIENT);
    CHECK(block_health_classify(-SE_IO, RESETTING)==BLOCK_ERR_TRANSIENT);
    CHECK(block_health_classify(-SE_NODEV, ONLINE)==BLOCK_ERR_DEVICE_GONE);
    CHECK(block_health_classify(-SE_IO, GONE)==BLOCK_ERR_DEVICE_GONE);
    CHECK(block_health_classify(-SE_IO, POWERED_OFF)==BLOCK_ERR_DEVICE_GONE);
    CHECK(block_health_classify(-SE_IO, FAILED)==BLOCK_ERR_PERMANENT);
    /* Request-level failures (range/protocol/ROFS) do not mark the device. */
    CHECK(block_health_classify(-SE_INVAL, ONLINE)==BLOCK_ERR_REQUEST);
    CHECK(block_health_classify(-SE_ROFS, ONLINE)==BLOCK_ERR_REQUEST);
    CHECK(block_health_classify(-SE_CANCELED, ONLINE)==BLOCK_ERR_REQUEST);
    /* A success completion on a device that has just gone is still gone. */
    CHECK(block_health_classify(0, GONE)==BLOCK_ERR_DEVICE_GONE);
    /* Device state dominates the status. */
    CHECK(block_health_classify(0, FAILED)==BLOCK_ERR_PERMANENT);

    /* --- retry only operations safe to retry. --- */
    CHECK(block_health_op_retry_safe(BLOCK_OP_READ)==1);
    CHECK(block_health_op_retry_safe(BLOCK_OP_WRITE)==1);
    CHECK(block_health_op_retry_safe(BLOCK_OP_FLUSH)==0);
    CHECK(block_health_op_retry_safe(99U)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_IO,ONLINE,0,2)==1);
    CHECK(block_health_retryable(BLOCK_OP_WRITE,0,-SE_TIMEDOUT,ONLINE,1,2)==1);
    CHECK(block_health_retryable(BLOCK_OP_FLUSH,0,-SE_IO,ONLINE,0,2)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_IO,ONLINE,2,2)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_IO,FAILED,0,2)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_IO,GONE,0,2)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_INVAL,ONLINE,0,2)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_NODEV,ONLINE,0,2)==0);
    CHECK(block_health_retryable(BLOCK_OP_READ,0,-SE_ROFS,ONLINE,0,2)==0);
    /* Priority does not change retry safety. */
    CHECK(block_health_retryable(BLOCK_OP_READ,2,-SE_IO,ONLINE,0,2)==1);
    CHECK(block_health_retryable(BLOCK_OP_FLUSH,2,-SE_IO,ONLINE,0,2)==0);

    /* --- health transitions. --- */
    CHECK(block_health_on_error(BLOCK_HEALTH_OK,BLOCK_ERR_TRANSIENT)==
          BLOCK_HEALTH_DEGRADED);
    CHECK(block_health_on_error(BLOCK_HEALTH_DEGRADED,BLOCK_ERR_TRANSIENT)==
          BLOCK_HEALTH_DEGRADED);
    CHECK(block_health_on_error(BLOCK_HEALTH_OK,BLOCK_ERR_PERMANENT)==
          BLOCK_HEALTH_FAILED);
    CHECK(block_health_on_error(BLOCK_HEALTH_DEGRADED,BLOCK_ERR_DEVICE_GONE)==
          BLOCK_HEALTH_GONE);
    /* A request-level failure never degrades the device. */
    CHECK(block_health_on_error(BLOCK_HEALTH_OK,BLOCK_ERR_REQUEST)==
          BLOCK_HEALTH_OK);
    CHECK(block_health_on_error(BLOCK_HEALTH_OK,BLOCK_ERR_NONE)==
          BLOCK_HEALTH_OK);
    /* Only a successful flush clears DEGRADED, and never FAILED/GONE. */
    CHECK(block_health_on_flush_ok(BLOCK_HEALTH_DEGRADED)==BLOCK_HEALTH_OK);
    CHECK(block_health_on_flush_ok(BLOCK_HEALTH_OK)==BLOCK_HEALTH_OK);
    CHECK(block_health_on_flush_ok(BLOCK_HEALTH_FAILED)==BLOCK_HEALTH_FAILED);
    CHECK(block_health_on_flush_ok(BLOCK_HEALTH_GONE)==BLOCK_HEALTH_GONE);
    CHECK(block_health_on_reset_ok(BLOCK_HEALTH_DEGRADED)==BLOCK_HEALTH_OK);
    CHECK(block_health_on_reset_ok(BLOCK_HEALTH_FAILED)==BLOCK_HEALTH_FAILED);
    CHECK(block_health_on_state(ONLINE)==BLOCK_HEALTH_OK);
    CHECK(block_health_on_state(RESETTING)==BLOCK_HEALTH_OK);
    CHECK(block_health_on_state(FAILED)==BLOCK_HEALTH_FAILED);
    CHECK(block_health_on_state(GONE)==BLOCK_HEALTH_GONE);
    CHECK(block_health_on_state(POWERED_OFF)==BLOCK_HEALTH_GONE);

    /* --- degraded/failed/gone policy. --- */
    CHECK(block_health_allows_io(BLOCK_HEALTH_OK,BLOCK_OP_READ,0)==1);
    CHECK(block_health_allows_io(BLOCK_HEALTH_OK,BLOCK_OP_WRITE,2)==1);
    CHECK(block_health_allows_io(BLOCK_HEALTH_OK,BLOCK_OP_FLUSH,1)==1);
    /* DEGRADED still serves I/O at every priority: availability is kept
     * while the failure is reported and cleared by the next clean FLUSH. */
    CHECK(block_health_allows_io(BLOCK_HEALTH_DEGRADED,BLOCK_OP_WRITE,0)==1);
    CHECK(block_health_allows_io(BLOCK_HEALTH_DEGRADED,BLOCK_OP_READ,2)==1);
    CHECK(block_health_allows_io(BLOCK_HEALTH_FAILED,BLOCK_OP_READ,0)==0);
    CHECK(block_health_allows_io(BLOCK_HEALTH_GONE,BLOCK_OP_READ,0)==0);
    CHECK(block_health_allows_io(BLOCK_HEALTH_OK,99U,0)==0);
    CHECK(block_health_allows_io(BLOCK_HEALTH_OK,BLOCK_OP_READ,3U)==0);

    /* --- write ordering: a failed flush fails every follower. --- */
    CHECK(block_health_flush_failure_fails_followers(BLOCK_OP_FLUSH,-SE_IO)==1);
    CHECK(block_health_flush_failure_fails_followers(BLOCK_OP_FLUSH,
                                                      -SE_TIMEDOUT)==1);
    CHECK(block_health_flush_failure_fails_followers(BLOCK_OP_FLUSH,0)==0);
    CHECK(block_health_flush_failure_fails_followers(BLOCK_OP_WRITE,-SE_IO)==0);
    CHECK(block_health_flush_failure_fails_followers(BLOCK_OP_READ,-SE_IO)==0);

    /* --- flush timeout. --- */
    CHECK(block_health_flush_timeout(0,100)==201U);
    CHECK(block_health_flush_timeout(250,100)==250U);
    CHECK(block_health_flush_timeout(0,0)==1U);
    CHECK(block_health_flush_timeout(0,0x7fffffffU)==0x7fffffffU);
    CHECK(block_health_flush_timeout(7,100)==7U);

    printf("block-health-test: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
