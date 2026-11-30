#ifndef HAPTICS_H
#define HAPTICS_H

#include <stdint.h>

/* DualSense haptics -> motor rumble.
 *
 * A PS5 game's DualSense haptics are an audio signal, not motor numbers, so they never reach
 * scePadVirtualDeviceGetRemoteSetting (that gives only classic rumble + triggers, see b91/b92).
 * But the haptic PCM is mixed inside orbis_audiod (the audio daemon) and can be read from its
 * memory. This module locates that buffer and turns its envelope into a 0-255 rumble level that
 * xbox_dongle.c mixes into the GIP 0x09 motor command.
 *
 * Research that found the buffer: ../../research/RESEARCH_NOTES.md ("BREAKTHROUGH"), and
 * research/rpdis_out/haptic_buffer_found.txt. The payload must already be elevated
 * (elevate_privileges, done at start-up) before haptics_init is useful.
 */

/* Locate the haptic buffer in orbis_audiod. Returns 1 if found, 0 otherwise.
 * Safe to call repeatedly; it re-scans only while not yet found. */
int haptics_init(void);

/* Read the buffer and update the envelope. Call about every 16-20 ms from one thread.
 * No-op (level decays to 0) until haptics_init has succeeded. */
void haptics_poll(void);

/* Current haptic envelope (what drives the motor), 0-255. 0 when idle, not found, or disabled. */
uint8_t haptics_level(void);

/* Raw rms of the buffer * 1000, before gate/transit/gain. For the dashboard while tuning. */
uint16_t haptics_rms_milli(void);

/* Whether the buffer was located. */
int haptics_found(void);

/* Enable/disable the feature at runtime (dashboard). Enabled by default. */
void haptics_set_enabled(int on);
int  haptics_enabled(void);

/* Keep the switch and the tuning across restarts: save after a change, load once at start-up. */
void haptics_save(void);
void haptics_load(void);

/* Runtime tuning (dashboard /api/haptics). Pass <0 (or 0 for gain) to leave a field unchanged.
 *   gain:       signal -> level scale
 *   gate_milli: silence threshold, in rms*1000
 *   mode:       1 = transient (fire on hits), 0 = mean (continuous)
 *   decay_pct:  envelope release, 0-99 (lower = punchier) */
void haptics_set_params(int gain, int gate_milli, int mode, int decay_pct);
void haptics_get_params(int *gain, int *gate_milli, int *mode, int *decay_pct);

/* Pull `frames` mono samples of the live haptic PCM as S16LE, for streaming to an Xbox pad's 3.5mm
 * jack (free-running read of the orbis_audiod buffer; independent of the rumble envelope). Returns
 * the number of frames written (0 if the buffer isn't located). Locates the buffer on demand. */
int haptics_audio_pull(int16_t *dst, int frames);

/* Read lag (ms) behind the wall clock for the jack-audio haptic read — slide it to sit behind the
 * mixer's write head for a clean, drift-free replay. */
void haptics_set_audio_lag(int ms);
int  haptics_audio_lag(void);

/* Which pool buffer the jack-audio read follows: <0 = auto (loudest), else a fixed buffer index
 * (0 = first real buffer). For A/B-ing which mixer-stage buffer is the true haptic output. */
void haptics_set_follow_buf(int idx);
int  haptics_follow_buf(void);

/* Game audio for the same jack: pull `frames` stereo frames (interleaved S16LE, 48 kHz) from one of
 * orbis_audiod's output-bus rings, following its write head. Returns the frames written, or 0 while
 * the rings aren't located or the cushion is refilling. Call only from the dongle thread. */
int  gameaudio_pull(int16_t *dst, int frames);
void gameaudio_reset(void);                  /* resync to the write head on the next pull */
void gameaudio_set_bus(int idx);             /* which ring to play, 0 = first */
int  gameaudio_bus(void);
int  gameaudio_buses(void);                  /* rings located so far */
void gameaudio_set_gain(int pct);            /* 100 = as mixed */
int  gameaudio_gain(void);

#endif /* HAPTICS_H */
