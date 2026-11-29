#include "player.h"
#include <stdlib.h>
#include <string.h>

static void apply_device_volume(AudioPlayer *p) {
    if (!p->hwo) return;
    int eff = p->muted ? 0 : p->volume;
    if (eff < 0) eff = 0;
    if (eff > 100) eff = 100;
    DWORD ch_vol = (DWORD)((eff * 0xFFFF) / 100);
    DWORD stereo_vol = (ch_vol & 0xFFFF) | ((ch_vol & 0xFFFF) << 16);
    waveOutSetVolume(p->hwo, stereo_vol);
}

static bool queue_buffer_locked(AudioPlayer *p, int idx) {
    if (!p->wav || !p->hwo) return false;

    uint32_t data_size = p->wav->data_size;
    if (p->feed_offset >= data_size) {
        if (p->loop) {
            p->feed_offset = 0;
        } else {
            p->eof_queued = true;
            return false;
        }
    }

    uint32_t copied = 0;
    while (copied < p->buf_size) {
        if (p->feed_offset >= data_size) {
            if (p->loop) {
                p->feed_offset = 0;
            } else {
                p->eof_queued = true;
                break;
            }
        }
        uint32_t avail = data_size - p->feed_offset;
        uint32_t want = p->buf_size - copied;
        uint32_t take = (avail < want) ? avail : want;
        memcpy(p->bufs[idx] + copied, p->wav->pcm_data + p->feed_offset, take);
        copied += take;
        p->feed_offset += take;
    }

    if (copied == 0) return false;

    WAVEHDR *hdr = &p->hdrs[idx];
    if (hdr->dwFlags & WHDR_PREPARED) {
        waveOutUnprepareHeader(p->hwo, hdr, sizeof(WAVEHDR));
    }
    memset(hdr, 0, sizeof(WAVEHDR));
    hdr->lpData = (LPSTR)p->bufs[idx];
    hdr->dwBufferLength = copied;

    if (waveOutPrepareHeader(p->hwo, hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        return false;
    }
    if (waveOutWrite(p->hwo, hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        waveOutUnprepareHeader(p->hwo, hdr, sizeof(WAVEHDR));
        return false;
    }
    return true;
}

static void prime_buffers_locked(AudioPlayer *p) {
    p->eof_queued = false;
    for (int i = 0; i < PLAYER_NUM_BUFFERS; i++) {
        if (!queue_buffer_locked(p, i)) {
            break;
        }
    }
}

static void reset_and_unprepare_locked(AudioPlayer *p) {
    if (!p->hwo) return;
    waveOutReset(p->hwo);
    for (int i = 0; i < PLAYER_NUM_BUFFERS; i++) {
        if (p->hdrs[i].dwFlags & WHDR_PREPARED) {
            waveOutUnprepareHeader(p->hwo, &p->hdrs[i], sizeof(WAVEHDR));
        }
        memset(&p->hdrs[i], 0, sizeof(WAVEHDR));
    }
}

static DWORD WINAPI audio_thread_proc(LPVOID param) {
    AudioPlayer *p = (AudioPlayer *)param;

    while (InterlockedCompareExchange(&p->quit_flag, 0, 0) == 0) {
        WaitForSingleObject(p->hEvent, 100);
        if (InterlockedCompareExchange(&p->quit_flag, 0, 0) != 0) {
            break;
        }

        bool finished = false;
        EnterCriticalSection(&p->cs);
        if (p->hwo && p->wav && p->state == PLAYER_PLAYING) {
            int in_flight = 0;
            for (int i = 0; i < PLAYER_NUM_BUFFERS; i++) {
                WAVEHDR *hdr = &p->hdrs[i];
                if (hdr->dwFlags & WHDR_DONE) {
                    waveOutUnprepareHeader(p->hwo, hdr, sizeof(WAVEHDR));
                    memset(hdr, 0, sizeof(WAVEHDR));
                }
                if (hdr->dwFlags & WHDR_PREPARED) {
                    in_flight++;
                } else if (!p->eof_queued) {
                    if (queue_buffer_locked(p, i)) {
                        in_flight++;
                    }
                }
            }
            if (p->eof_queued && in_flight == 0) {
                waveOutReset(p->hwo);
                p->state = PLAYER_STOPPED;
                p->feed_offset = 0;
                p->play_base_offset = 0;
                p->eof_queued = false;
                finished = true;
            }
        }
        LeaveCriticalSection(&p->cs);

        if (finished && p->notify_hwnd) {
            PostMessageW(p->notify_hwnd, p->notify_msg, 0, 0);
        }
    }
    return 0;
}

bool player_init(AudioPlayer *p, HWND notify_hwnd, UINT notify_msg) {
    if (!p) return false;
    memset(p, 0, sizeof(*p));
    InitializeCriticalSection(&p->cs);
    p->volume = 85;
    p->muted = false;
    p->loop = false;
    p->notify_hwnd = notify_hwnd;
    p->notify_msg = notify_msg;

    p->hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!p->hEvent) {
        DeleteCriticalSection(&p->cs);
        return false;
    }

    p->hThread = CreateThread(NULL, 0, audio_thread_proc, p, 0, NULL);
    if (!p->hThread) {
        CloseHandle(p->hEvent);
        DeleteCriticalSection(&p->cs);
        return false;
    }
    return true;
}

void player_destroy(AudioPlayer *p) {
    if (!p) return;
    InterlockedExchange(&p->quit_flag, 1);
    if (p->hEvent) SetEvent(p->hEvent);
    if (p->hThread) {
        WaitForSingleObject(p->hThread, 3000);
        CloseHandle(p->hThread);
        p->hThread = NULL;
    }
    player_unload(p);
    if (p->hEvent) {
        CloseHandle(p->hEvent);
        p->hEvent = NULL;
    }
    DeleteCriticalSection(&p->cs);
}

bool player_load(AudioPlayer *p, const WavFile *wav, wchar_t *err_buf, size_t err_cap) {
    if (!p || !wav) return false;
    player_unload(p);

    EnterCriticalSection(&p->cs);

    const WAVEFORMATEX *wf = &wav->fmt_ext.Format;
    MMRESULT res = waveOutOpen(&p->hwo, WAVE_MAPPER, wf,
                               (DWORD_PTR)p->hEvent, 0, CALLBACK_EVENT);
    if (res != MMSYSERR_NOERROR) {
        p->hwo = NULL;
        LeaveCriticalSection(&p->cs);
        if (err_buf && err_cap > 0) {
            wcsncpy(err_buf, L"Audio device rejected this WAV format.", err_cap - 1);
            err_buf[err_cap - 1] = L'\0';
        }
        return false;
    }

    /* ~80ms per buffer, aligned to nBlockAlign. */
    uint32_t align = wf->nBlockAlign;
    uint32_t bytes_per_buf = (wf->nAvgBytesPerSec / 12);
    if (bytes_per_buf < align * 256) bytes_per_buf = align * 256;
    bytes_per_buf -= (bytes_per_buf % align);
    if (bytes_per_buf == 0) bytes_per_buf = align * 256;

    p->buf_size = bytes_per_buf;
    for (int i = 0; i < PLAYER_NUM_BUFFERS; i++) {
        p->bufs[i] = (uint8_t *)malloc(p->buf_size);
        if (!p->bufs[i]) {
            for (int j = 0; j < i; j++) {
                free(p->bufs[j]);
                p->bufs[j] = NULL;
            }
            waveOutClose(p->hwo);
            p->hwo = NULL;
            LeaveCriticalSection(&p->cs);
            if (err_buf && err_cap > 0) {
                wcsncpy(err_buf, L"Out of memory allocating audio buffers.", err_cap - 1);
                err_buf[err_cap - 1] = L'\0';
            }
            return false;
        }
    }

    p->wav = wav;
    p->state = PLAYER_STOPPED;
    p->feed_offset = 0;
    p->play_base_offset = 0;
    p->eof_queued = false;
    apply_device_volume(p);

    LeaveCriticalSection(&p->cs);
    return true;
}

void player_unload(AudioPlayer *p) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (p->hwo) {
        reset_and_unprepare_locked(p);
        waveOutClose(p->hwo);
        p->hwo = NULL;
    }
    for (int i = 0; i < PLAYER_NUM_BUFFERS; i++) {
        free(p->bufs[i]);
        p->bufs[i] = NULL;
        memset(&p->hdrs[i], 0, sizeof(WAVEHDR));
    }
    p->wav = NULL;
    p->state = PLAYER_STOPPED;
    p->feed_offset = 0;
    p->play_base_offset = 0;
    p->eof_queued = false;
    LeaveCriticalSection(&p->cs);
}

void player_play(AudioPlayer *p) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (p->hwo && p->wav) {
        if (p->state == PLAYER_PAUSED) {
            waveOutRestart(p->hwo);
            p->state = PLAYER_PLAYING;
        } else if (p->state == PLAYER_STOPPED) {
            p->play_base_offset = p->feed_offset;
            p->state = PLAYER_PLAYING;
            prime_buffers_locked(p);
        }
    }
    LeaveCriticalSection(&p->cs);
}

void player_pause(AudioPlayer *p) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (p->hwo && p->state == PLAYER_PLAYING) {
        waveOutPause(p->hwo);
        p->state = PLAYER_PAUSED;
    }
    LeaveCriticalSection(&p->cs);
}

void player_stop(AudioPlayer *p) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (p->hwo) {
        reset_and_unprepare_locked(p);
        p->state = PLAYER_STOPPED;
        p->feed_offset = 0;
        p->play_base_offset = 0;
        p->eof_queued = false;
    }
    LeaveCriticalSection(&p->cs);
}

void player_seek(AudioPlayer *p, double seconds) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (p->hwo && p->wav) {
        if (seconds < 0.0) seconds = 0.0;
        if (seconds > p->wav->duration_sec) seconds = p->wav->duration_sec;

        uint32_t align = p->wav->fmt_ext.Format.nBlockAlign;
        uint32_t bps = p->wav->fmt_ext.Format.nSamplesPerSec * align;
        uint32_t target = (uint32_t)(seconds * (double)bps);
        target -= (target % align);
        if (target > p->wav->data_size) target = p->wav->data_size;

        PlayerState prev = p->state;
        reset_and_unprepare_locked(p);
        p->feed_offset = target;
        p->play_base_offset = target;
        p->eof_queued = false;

        if (prev == PLAYER_PLAYING) {
            p->state = PLAYER_PLAYING;
            prime_buffers_locked(p);
        } else if (prev == PLAYER_PAUSED) {
            p->state = PLAYER_PAUSED;
            prime_buffers_locked(p);
            waveOutPause(p->hwo);
        } else {
            p->state = PLAYER_STOPPED;
        }
    }
    LeaveCriticalSection(&p->cs);
}

void player_set_volume(AudioPlayer *p, int volume_0_to_100) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (volume_0_to_100 < 0) volume_0_to_100 = 0;
    if (volume_0_to_100 > 100) volume_0_to_100 = 100;
    p->volume = volume_0_to_100;
    apply_device_volume(p);
    LeaveCriticalSection(&p->cs);
}

void player_set_muted(AudioPlayer *p, bool muted) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    p->muted = muted;
    apply_device_volume(p);
    LeaveCriticalSection(&p->cs);
}

void player_set_loop(AudioPlayer *p, bool loop) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    p->loop = loop;
    LeaveCriticalSection(&p->cs);
}

PlayerState player_get_state(AudioPlayer *p) {
    if (!p) return PLAYER_STOPPED;
    EnterCriticalSection(&p->cs);
    PlayerState s = p->state;
    LeaveCriticalSection(&p->cs);
    return s;
}

double player_get_position_sec(AudioPlayer *p) {
    if (!p) return 0.0;
    EnterCriticalSection(&p->cs);
    double pos_sec = 0.0;
    if (p->wav && p->wav->data_size > 0) {
        uint32_t byte_pos = p->play_base_offset;
        if (p->hwo && (p->state == PLAYER_PLAYING || p->state == PLAYER_PAUSED)) {
            MMTIME mmt;
            memset(&mmt, 0, sizeof(mmt));
            mmt.wType = TIME_BYTES;
            if (waveOutGetPosition(p->hwo, &mmt, sizeof(mmt)) == MMSYSERR_NOERROR &&
                mmt.wType == TIME_BYTES) {
                uint64_t total = (uint64_t)p->play_base_offset + (uint64_t)mmt.u.cb;
                if (p->loop) {
                    byte_pos = (uint32_t)(total % p->wav->data_size);
                } else {
                    byte_pos = (total > p->wav->data_size) ? p->wav->data_size : (uint32_t)total;
                }
            }
        }
        uint32_t bytes_per_sec = p->wav->fmt_ext.Format.nSamplesPerSec *
                                 p->wav->fmt_ext.Format.nBlockAlign;
        if (bytes_per_sec > 0) {
            pos_sec = (double)byte_pos / (double)bytes_per_sec;
        }
    }
    LeaveCriticalSection(&p->cs);
    return pos_sec;
}

double player_get_duration_sec(AudioPlayer *p) {
    if (!p) return 0.0;
    EnterCriticalSection(&p->cs);
    double d = p->wav ? p->wav->duration_sec : 0.0;
    LeaveCriticalSection(&p->cs);
    return d;
}
