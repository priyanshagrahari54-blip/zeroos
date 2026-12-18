#include <zeroos/desktop/vault.h>
#include <zeroos/syscall.h>
/* The syscall returns only after durable reservation; unavailable or unsafe
 * platform setup must fail closed. The provider holds no caller-owned state. */
static int system_nonce(void *ctx,uint8_t nonce[ZD_VAULT_NONCE_LEN]) {
    (void)ctx;
    return (int)zeroos_vault_nonce(nonce);
}
int zd_vault_use_system_nonce(struct zd_vault *vault) {
    return zd_vault_set_nonce_source(vault,system_nonce,0);
}
