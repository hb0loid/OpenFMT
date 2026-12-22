#ifndef _USF_VOICE_TRACE_H_
#define _USF_VOICE_TRACE_H_

/* Voice tracing for importing USF as an editable module (OpenFMT).
   The HLE audio lists report what they do with each voice: where the
   compressed sample data came from, the decoded frames, the resampler
   pitch and the mixer gains. All DMEM offsets are relative to the HLE
   audio buffer, as the audio list commands use them. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct usf_voice_trace
{
    void *ctx;
    /* Cartridge to RDRAM DMA: len bytes from ROM offset rom to RDRAM address dram. */
    void (*pi_dma)(void *ctx, uint32_t dram, uint32_t rom, uint32_t len);
    /* Audio interface DMA: samples stereo frames from RDRAM address dram played at rate Hz. */
    void (*ai_dma)(void *ctx, uint32_t rate, uint32_t dram, uint32_t samples);
    /* DMEM bookkeeping. */
    void (*load)(void *ctx, uint16_t dmem, uint32_t dram, uint16_t count);
    void (*move)(void *ctx, uint16_t dmemo, uint16_t dmemi, uint16_t count);
    void (*clear)(void *ctx, uint16_t dmem, uint16_t count);
    void (*save)(void *ctx, uint16_t dmem, uint32_t dram, uint16_t count);
    /* ADPCM decode. history: the 16 samples the decoder started from (loop state
       when loop is set), frame_dmem: DMEM offset of each frame's header byte,
       samples: 16 decoded samples per frame. dmemo: where the output starts
       (history first), bytes: output byte count without the history.
       frame_bytes: the compressed bytes of each frame, 9 per frame (5 used for 2-bit). */
    void (*adpcm)(void *ctx, int init, int loop, int two_bit, uint32_t state,
                  uint16_t dmemo, uint16_t bytes, const int16_t *history,
                  unsigned frames, const uint16_t *frame_dmem, const uint8_t *frame_bytes,
                  const int16_t *samples);
    /* Resampler. pitch is Q16.16 input samples per output sample. */
    void (*resample)(void *ctx, uint16_t dmemi, uint16_t dmemo, uint16_t bytes, uint32_t pitch);
    /* Envelope mixer. Gains are averages over the processed samples, Q15.
       dmem_out: where the dry left output starts (its offset shows where in
       the audio frame the voice is mixed). */
    void (*envmix)(void *ctx, uint16_t dmemi, uint16_t dmem_out, uint16_t bytes,
                   int32_t dry_l, int32_t dry_r, int32_t wet_l, int32_t wet_r);
    /* Reverb probing. With wet_mute set, voices are not sent to the wet bus.
       bus is called after each mixed voice that has a wet send, with the
       samples of the dry and wet buses it was mixed into (word-swapped order). */
    int wet_mute;
    void (*bus)(void *ctx, int16_t *dry_l, int16_t *dry_r, int16_t *wet_l, int16_t *wet_r, unsigned samples);
    /* End of one audio list. */
    void (*task_end)(void *ctx);
} usf_voice_trace;

void usf_set_voice_trace(void *state, const usf_voice_trace *trace);

#ifdef __cplusplus
}
#endif

#endif
