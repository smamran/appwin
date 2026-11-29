#ifndef WAV_H
#define WAV_H

#include <windows.h>
#include <mmreg.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct WavPeak {
    float min_val;
    float max_val;
} WavPeak;

typedef struct WavFile {
    WAVEFORMATEXTENSIBLE fmt_ext;
    uint32_t data_offset;
    uint32_t data_size;
    uint8_t *pcm_data;
    double duration_sec;
    wchar_t file_path[MAX_PATH];
} WavFile;

/* Loads a WAV file from disk into memory. Returns true on success.
 * On failure, writes a short human-readable error into err_buf (if non-NULL). */
bool wav_load(const wchar_t *path, WavFile *out_wav, wchar_t *err_buf, size_t err_cap);

/* Frees memory owned by WavFile and zeroes the struct. */
void wav_free(WavFile *wav);

/* Computes `num_bins` min/max amplitude peaks in [-1.0, 1.0] for waveform rendering.
 * `out_peaks` must have capacity for `num_bins` elements. */
void wav_compute_peaks(const WavFile *wav, WavPeak *out_peaks, int num_bins);

/* Returns a static wide-string label for the audio format (e.g., L"PCM", L"IEEE Float"). */
const wchar_t *wav_format_name(const WavFile *wav);

#endif /* WAV_H */
