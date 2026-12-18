#ifndef ZEROOS_DESKTOP_UPDATE_AB_SERVICE_H
#define ZEROOS_DESKTOP_UPDATE_AB_SERVICE_H
#include <zeroos/desktop/update_ab_store.h>

/* Startup gate for the experimental A/B backend. Zero-initialize the service
 * before first use. All calls require external serialization and stable
 * exclusive media/selector ownership. The caller is
 * responsible for trusted key provisioning and rollback-protected storage;
 * this service does not establish a bootloader or firmware trust boundary. */
struct zd_ab_service {
    struct zd_ab_storage backend;
    struct zd_snapshots snapshots;
    struct zd_update update;
    uint8_t ready;
};
/* Rebuild volatile state, authenticate trust key and recover a durable
 * checkpoint before accepting work. allow_blank is ONLY for a newly and
 * explicitly provisioned device with no previous transaction. A missing
 * checkpoint on an existing device must fail closed; this code cannot detect
 * erased or replayed media and relies on platform protection against both. */
int zd_ab_service_open(struct zd_ab_service *service,
                       const struct zd_ab_storage_ops *io,
                       uint32_t sectors_per_slot,
                       const uint8_t public_key[32],int allow_blank);
int zd_ab_service_begin(struct zd_ab_service *service,const char *version);
int zd_ab_service_verify(struct zd_ab_service *service,const char *version,
                         const uint8_t *payload,uint32_t length,
                         const uint8_t signature[ZD_UPDATE_SIGNATURE_LEN]);
int zd_ab_service_event(struct zd_ab_service *service,int event);
int zd_ab_service_state(const struct zd_ab_service *service);
#endif
