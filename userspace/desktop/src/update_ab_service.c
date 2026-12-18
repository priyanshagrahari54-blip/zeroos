#include <zeroos/desktop/update_ab_service.h>

int zd_ab_service_open(struct zd_ab_service *s,const struct zd_ab_storage_ops *io,
                       uint32_t sectors,const uint8_t key[32],int allow_blank) {
    struct zd_update_slot_ops slots;
    struct zd_snapshot_ops snapshot_ops={0};
    struct zd_update_ops update_ops;
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    char active[ZD_UPDATE_SLOT_NAME_MAX],inactive[ZD_UPDATE_SLOT_NAME_MAX];
    int rc;
    if (!s) return -22;
    /* The interface is unavailable even on invalid re-open attempts. */
    s->ready=0;
    if (!io || !key || (allow_blank!=0 && allow_blank!=1)) return -22;
    rc=zd_ab_storage_bind(&s->backend,io,sectors,&slots);
    if (rc) return rc;
    snapshot_ops.update=slots;
    zd_snapshots_init(&s->snapshots,&snapshot_ops);
    rc=zd_snapshots_bind_update(&s->snapshots,&update_ops);
    if (rc) return rc;
    zd_update_init(&s->update,&update_ops);
    rc=zd_update_set_trust_key(&s->update,key);
    if (rc) return rc;
    rc=zd_journal_sector_load(&s->backend.io.checkpoint,record);
    if (rc==-2 && allow_blank) {
        /* Even on a new device, unfinished A/B metadata is not disposable. */
        rc=slots.resolve_slots(slots.ctx,active,sizeof(active),inactive,sizeof(inactive));
    } else if (!rc) {
        rc=zd_update_journal_recover(&s->update,record,sizeof(record));
        if (!rc)
            rc=slots.resolve_slots(slots.ctx,active,sizeof(active),inactive,sizeof(inactive));
    }
    for (unsigned i=0;i<sizeof(record);++i) ((volatile uint8_t *)record)[i]=0;
    if (rc) return rc;
    s->ready=1;
    return 0;
}
int zd_ab_service_begin(struct zd_ab_service *s,const char *version) {
    return !s ? -22 : !s->ready ? -16 : zd_update_begin(&s->update,version);
}
int zd_ab_service_verify(struct zd_ab_service *s,const char *version,
                         const uint8_t *payload,uint32_t length,
                         const uint8_t signature[ZD_UPDATE_SIGNATURE_LEN]) {
    return !s ? -22 : !s->ready ? -16 :
        zd_update_verify_signed_payload(&s->update,version,payload,length,signature);
}
int zd_ab_service_event(struct zd_ab_service *s,int event) {
    return !s ? -22 : !s->ready ? -16 : zd_update_event(&s->update,event);
}
int zd_ab_service_state(const struct zd_ab_service *s) {
    return !s ? -22 : !s->ready ? -16 : zd_update_state(&s->update);
}
