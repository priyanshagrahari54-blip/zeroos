/* zopus.c — Opus decoder API over the verbatim libopus CELT core
 * (zopus_celt.c/ent/fft amalgam). CELT-only packets (TOC config 16-19);
 * SILK/hybrid land later. Packet framing follows RFC 6716 §3.2.5 with the
 * same logic as libopus opus_packet_parse_impl (BSD-3-Clause).
 *
 * Zero heap: the CELT decoder lives in ctx->dec (static blob), the mode is
 * the compiled-in static 48 kHz mode (zopus_tables.h).
 */
#include "zopus_int.h"
#include "zopus_tables.h"

#include <zeroos/desktop/zopus.h>
#include <zeroos/desktop/common.h>

/* ------------------------------------------------------------------ */
/* libopus-compatible static mode lookup (modes.c non-CUSTOM_MODES path) */
OpusCustomMode *opus_custom_mode_create(opus_int32 Fs, int frame_size,
                                        int *error) {
  int i, j;
  for (i = 0; i < TOTAL_MODES; i++) {
    for (j = 0; j < 4; j++) {
      if (Fs == static_mode_list[i]->Fs &&
          (frame_size << j) == static_mode_list[i]->shortMdctSize *
                                   static_mode_list[i]->nbShortMdcts) {
        if (error) *error = OPUS_OK;
        return (OpusCustomMode *)static_mode_list[i];
      }
    }
  }
  if (error) *error = OPUS_BAD_ARG;
  return NULL;
}

/* ------------------------------------------------------------------ */
/* Packet framing (opus.c: parse_size + opus_packet_parse_impl logic). */
static int zopus_parse_size(const uint8_t *data, int32_t len, int16_t *size) {
  if (len < 1) {
    *size = -1;
    return -1;
  } else if (data[0] < 252) {
    *size = data[0];
    return 1;
  } else if (len < 2) {
    *size = -1;
    return -1;
  } else {
    *size = (int16_t)(4 * data[1] + data[0]);
    return 2;
  }
}

static int zopus_samples_per_frame(uint8_t toc, int32_t Fs) {
  int audiosize;
  if (toc & 0x80) {
    audiosize = ((toc >> 3) & 0x3);
    audiosize = (Fs << audiosize) / 400;
  } else if ((toc & 0x60) == 0x60) {
    audiosize = (toc & 0x08) ? Fs / 50 : Fs / 100;
  } else {
    audiosize = ((toc >> 3) & 0x3);
    if (audiosize == 3) audiosize = Fs * 60 / 1000;
    else audiosize = (Fs << audiosize) / 100;
  }
  return audiosize;
}

/* Returns frame count (>0) or -ZD_EINVAL. frames[] point into data. */
static int zopus_parse_packet(const uint8_t *data, int32_t len, uint8_t *toc_out,
                              const uint8_t *frames[48], int16_t sizes[48]) {
  int i, bytes, count, cbr;
  uint8_t ch, toc;
  int32_t last_size;

  if (!data || len <= 0) return -ZD_EINVAL;
  toc = *data++;
  len--;
  last_size = len;
  cbr = 0;
  switch (toc & 0x3) {
    case 0: /* one frame */
      count = 1;
      frames[0] = data;
      sizes[0] = (int16_t)last_size;
      break;
    case 1: /* two CBR frames */
      count = 2;
      cbr = 1;
      if (len & 0x1) return -ZD_EINVAL;
      last_size = len / 2;
      sizes[0] = (int16_t)last_size;
      frames[0] = data;
      frames[1] = data + last_size;
      sizes[1] = (int16_t)last_size;
      break;
    case 2: /* two VBR frames */
      count = 2;
      bytes = zopus_parse_size(data, len, sizes);
      if (bytes < 0) return -ZD_EINVAL;
      len -= bytes;
      if (sizes[0] < 0 || sizes[0] > len) return -ZD_EINVAL;
      data += bytes;
      frames[0] = data;
      frames[1] = data + sizes[0];
      sizes[1] = (int16_t)(len - sizes[0]);
      break;
    default: /* 3: multiple CBR/VBR frames */
      if (len < 1) return -ZD_EINVAL;
      ch = *data++;
      count = ch & 0x3F;
      if (count <= 0 || count > 48) return -ZD_EINVAL;
      len--;
      if (ch & 0x40) { /* padding */
        int32_t pad = 0;
        int p;
        do {
          int tmp;
          if (len <= 0) return -ZD_EINVAL;
          p = *data++;
          len--;
          tmp = p == 255 ? 254 : p;
          len -= tmp;
          pad += tmp;
        } while (p == 255);
        (void)pad;
      }
      if (len < 0) return -ZD_EINVAL;
      cbr = !(ch & 0x80);
      if (!cbr) { /* VBR */
        last_size = len;
        for (i = 0; i < count - 1; i++) {
          bytes = zopus_parse_size(data, len, sizes + i);
          if (bytes < 0) return -ZD_EINVAL;
          len -= bytes;
          if (sizes[i] < 0 || sizes[i] > len) return -ZD_EINVAL;
          data += bytes;
          last_size -= bytes + sizes[i];
        }
        if (last_size < 0) return -ZD_EINVAL;
        sizes[count - 1] = (int16_t)last_size;
        frames[0] = data;
        for (i = 1; i < count; i++) frames[i] = frames[i - 1] + sizes[i - 1];
      } else { /* CBR */
        last_size = len / count;
        if (last_size * count != len || last_size > 32767) return -ZD_EINVAL;
        for (i = 0; i < count - 1; i++) sizes[i] = (int16_t)last_size;
        sizes[count - 1] = (int16_t)last_size;
        frames[0] = data;
        for (i = 1; i < count; i++) frames[i] = frames[i - 1] + sizes[i - 1];
      }
      break;
  }
  if (toc_out) *toc_out = toc;
  return count;
}

/* TOC bandwidth for CELT-only configs 16-19: NB/WB/SWB/FB (opus_decoder.c). */
static int zopus_celt_endband(int bandwidth) {
  static const int endb[4] = {13, 17, 19, 21};
  return endb[bandwidth & 3];
}

/* ------------------------------------------------------------------ */
int zopus_init(struct zopus_ctx *c, uint32_t sample_rate, uint8_t channels) {
  CELTDecoder *st;
  int err = 0;
  OpusCustomMode *m;

  if (!c) return -ZD_EINVAL;
  zd_memset(c, 0, sizeof(*c));
  switch (sample_rate) {
    case 8000: case 12000: case 16000: case 24000: case 48000:
      break;
    default:
      return -ZD_EINVAL;
  }
  if (channels < 1 || channels > ZOPUS_MAX_CH) return -ZD_EINVAL;

  c->sample_rate = sample_rate;
  c->channels = channels;

  /* CELT decoder: 48 kHz static mode, resampled to the API rate — exactly
   * what libopus celt_decoder_init does. */
  m = opus_custom_mode_create(48000, 960, &err);
  if (!m || err != OPUS_OK) return -ZD_ESTATE;
  if (opus_custom_decoder_get_size(m, channels) > (int)sizeof(c->dec))
    return -ZD_ESTATE;
  st = (CELTDecoder *)(void *)c->dec;
  if (celt_decoder_init(st, (opus_int32)sample_rate, channels) != OPUS_OK)
    return -ZD_ESTATE;
  opus_custom_decoder_ctl(st, CELT_SET_SIGNALLING(0));
  return 0;
}

int zopus_decode(struct zopus_ctx *c, const uint8_t *packet, uint32_t len) {
  CELTDecoder *st;
  const uint8_t *frames[48];
  int16_t sizes[48];
  uint8_t toc;
  int count, i, config, stream_channels, bandwidth, endband;
  int fs_api, fs48, out_ch, total;
  int32_t last_len;

  if (!c || !packet || len == 0) return -ZD_EINVAL;
  if (len > 7650) return -ZD_EINVAL; /* Opus packet hard limit */
  if (!c->sample_rate) return -ZD_ESTATE;
  st = (CELTDecoder *)(void *)c->dec;

  count = zopus_parse_packet(packet, (int32_t)len, &toc, frames, sizes);
  if (count < 0) return count;

  config = (toc >> 3) & 0x1F;
  if (config < 16) {
    /* SILK-only / hybrid: not implemented yet. */
    return -ZD_ENODEV;
  }
  /* CELT-only: configs 16-31 = bandwidth(2b: NB/WB/SWB/FB) x frame size. */

  stream_channels = 1 + ((toc >> 2) & 1);
  bandwidth = (toc >> 5) & 3;           /* 0=NB 1=WB 2=SWB 3=FB */
  endband = zopus_celt_endband(bandwidth);
  fs48 = zopus_samples_per_frame(toc, 48000);
  fs_api = zopus_samples_per_frame(toc, (int32_t)c->sample_rate);
  if (fs_api <= 0 || fs_api > 960) return -ZD_EINVAL;

  c->bandwidth = (uint8_t)bandwidth;
  c->frame_samples = (uint16_t)fs_api;

  opus_custom_decoder_ctl(st, CELT_SET_END_BAND(endband));
  opus_custom_decoder_ctl(st, CELT_SET_CHANNELS(stream_channels));

  /* celt_decode_with_ec writes fs * c->channels samples: celt_synthesis
   * already folds mono->stereo (CC==2,C==1) and downmixes stereo->mono
   * (CC==1,C==2) in the frequency domain, exactly like the reference. */
  out_ch = c->channels;
  total = 0;
  for (i = 0; i < count; ++i) {
    int ret, n, ch;
    int want = c->channels;
    last_len = sizes[i];
    if (last_len <= 1) {
      /* Empty/lost frame: PLC. */
      ret = celt_decode_with_ec(st, NULL, 0, c->scratch, fs_api, NULL, 0);
    } else {
      ret = celt_decode_with_ec(st, frames[i], (int)last_len, c->scratch,
                                fs_api, NULL, 0);
    }
    if (ret < 0) return -ZD_EINVAL;
    /* Convert this frame's float PCM to interleaved int16 (API channels). */
    for (n = 0; n < fs_api; ++n) {
      if (want == out_ch) {
        for (ch = 0; ch < want; ++ch) {
          c->pcm[(total + n) * want + ch] =
              RES2INT16(c->scratch[n * out_ch + ch]);
        }
      } else if (want == 2 && out_ch == 1) {
        int16_t v = RES2INT16(c->scratch[n]);
        c->pcm[(total + n) * 2] = v;
        c->pcm[(total + n) * 2 + 1] = v;
      } else { /* stereo -> mono */
        float mix = 0.5f * (c->scratch[n * 2] + c->scratch[n * 2 + 1]);
        c->pcm[total + n] = RES2INT16(mix);
      }
    }
    total += fs_api;
  }
  (void)fs48;

  c->pcm_samples = (uint32_t)total;
  return total;
}
