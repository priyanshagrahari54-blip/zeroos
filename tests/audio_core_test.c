#include <assert.h>
#include <stdio.h>
#include "../kernel/audio_core.h"
int main(void){
    int16_t store[4],in[]={1,2,3,4,5},out[6]={0};
    struct audio_ring r;
    assert(audio_ring_init(&r,store,4)==0);
    assert(audio_ring_write(&r,in,5)==4&&r.overruns==1);
    assert(audio_ring_read(&r,out,6)==4&&r.underruns==1);
    assert(out[0]==1&&out[3]==4&&r.used==0);

    /* ZeroSpatial 3D Surround DSP test (honest open spatializer, zero FP). */
    struct zspatial_ctx sp;
    zspatial_init(&sp, ZSPATIAL_CINEMA_3D);
    int16_t pcm[64];
    for (int i = 0; i < 32; ++i) { pcm[i*2] = 12000; pcm[i*2+1] = 2000; }
    assert(zspatial_process_stereo(&sp, pcm, 32U) == 0);
    assert(sp.frames_processed == 32ULL);
    /* Widening must increase stereo separation (L - R). */
    assert((pcm[0] - pcm[1]) > 10000);
    puts("audio-core-test: PASS");
    return 0;
}
