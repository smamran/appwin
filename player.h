#ifndef PLAYER_H
#define PLAYER_H

#include <windows.h>
#include <mmsystem.h>
#include <stdbool.h>
#include <stdint.h>
#include "wav.h"

#define PLAYER_NUM_BUFFERS 4

typedef enum PlayerState {
    PLAYER_STOPPED = 0,
    PLAYER_PLAYING = 1,
    PLAYER_PAUSED  = 2
} PlayerState;

typedef struct AudioPlayer {
    CRITICAL_SECTION cs;
    HANDLE hEvent;
    HANDLE hThread;
    volatile LONG quit_flag;

    HWAVEOUT hwo;
    WAVEHDR hdrs[PLAYER_NUM_BUFFERS];
    uint8_t *bufs[PLAYER_NUM_BUFFERS];
    uint32_t buf_size;

    const WavFile *wav;
    PlayerState state;

    uint32_t feed_offset;
    uint32_t play_base_offset;
    bool eof_queued;

    int volume; /* 0..100 */
    bool muted;
    bool loop;

    HWND notify_hwnd;
    UINT notify_msg;
} AudioPlayer;

/* Initializes the audio player. `notify_hwnd` receives `notify_msg` when playback finishes. */
bool player_init(AudioPlayer *p, HWND notify_hwnd, UINT notify_msg);

/* Shuts down the audio player and frees resources. */
void player_destroy(AudioPlayer *p);

/* Loads a WavFile into the player (stops any current playback). */
bool player_load(AudioPlayer *p, const WavFile *wav, wchar_t *err_buf, size_t err_cap);

/* Unloads the current WavFile and closes the audio device. */
void player_unload(AudioPlayer *p);

/* Playback controls. */
void player_play(AudioPlayer *p);
void player_pause(AudioPlayer *p);
void player_stop(AudioPlayer *p);
void player_seek(AudioPlayer *p, double seconds);

/* Volume & loop controls. */
void player_set_volume(AudioPlayer *p, int volume_0_to_100);
void player_set_muted(AudioPlayer *p, bool muted);
void player_set_loop(AudioPlayer *p, bool loop);

/* Queries. */
PlayerState player_get_state(AudioPlayer *p);
double player_get_position_sec(AudioPlayer *p);
double player_get_duration_sec(AudioPlayer *p);

#endif /* PLAYER_H */
