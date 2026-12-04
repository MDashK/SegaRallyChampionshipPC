/* audio.h - the software mixer: DirectSound voices + one MP3 stream (the
 * CD music), 44100 Hz stereo out through the platform. */
#ifndef AUDIO_H
#define AUDIO_H
#include <stdint.h>

typedef struct AVoice {
    uint8_t *data;              /* the buffer's bytes (shared by duplicates) */
    uint32_t len;               /* bytes */
    int bits, channels;
    uint32_t freq;              /* playback rate (Hz) */
    uint64_t pos;               /* 48.16 position in frames (a 32-bit 16.16 one wrapped at 65536
                                   frames: the 2 s 44.1 kHz title voice looped forever) */
    int playing, looping;
    int lvol, rvol;             /* 0..256 */
    struct AVoice *next;
} AVoice;

extern int g_bgm_volume, g_sfx_volume;   /* % (0..200), the port menu */
void audio_init(void);
void audio_voice_add(AVoice *v);
void audio_voice_remove(AVoice *v);
void audio_lock(void);
void audio_unlock(void);

/* music: play a file (loaded and decoded off the game thread); on_end is
 * called from audio_update() on the game thread when it finishes */
int  audio_music_play(const char *path, void (*on_end)(void));
int  audio_music_play_after_fade(const char *path, void (*on_end)(void), int ms);   /* the current one faded out first */
void audio_music_stop(void);
void audio_music_fade_out(int ms);   /* quieter over ms, then stopped */
void audio_music_pause(void);        /* stopped where it is */
int  audio_music_resume(void);       /* on from there: 1, or 0 if nothing was paused */
int  audio_music_busy(void);    /* loading or playing */
void audio_update(void);

#endif
