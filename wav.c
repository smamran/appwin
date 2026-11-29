#include "wav.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* KSDATAFORMAT_SUBTYPE_PCM and IEEE_FLOAT GUIDs */
static const GUID GUID_SUBTYPE_PCM = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};
static const GUID GUID_SUBTYPE_IEEE_FLOAT = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}
};

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void set_err(wchar_t *buf, size_t cap, const wchar_t *msg) {
    if (buf && cap > 0) {
        wcsncpy(buf, msg, cap - 1);
        buf[cap - 1] = L'\0';
    }
}

static bool is_supported_format(const WAVEFORMATEXTENSIBLE *ext) {
    uint16_t tag = ext->Format.wFormatTag;
    uint16_t bps = ext->Format.wBitsPerSample;

    if (tag == WAVE_FORMAT_PCM) {
        return (bps == 8 || bps == 16 || bps == 24 || bps == 32);
    }
    if (tag == WAVE_FORMAT_IEEE_FLOAT) {
        return (bps == 32);
    }
    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (memcmp(&ext->SubFormat, &GUID_SUBTYPE_PCM, sizeof(GUID)) == 0) {
            return (bps == 8 || bps == 16 || bps == 24 || bps == 32);
        }
        if (memcmp(&ext->SubFormat, &GUID_SUBTYPE_IEEE_FLOAT, sizeof(GUID)) == 0) {
            return (bps == 32);
        }
    }
    return false;
}

bool wav_load(const wchar_t *path, WavFile *out_wav, wchar_t *err_buf, size_t err_cap) {
    if (!path || !out_wav) {
        set_err(err_buf, err_cap, L"Invalid arguments.");
        return false;
    }

    memset(out_wav, 0, sizeof(*out_wav));

    HANDLE hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        set_err(err_buf, err_cap, L"Could not open file.");
        return false;
    }

    LARGE_INTEGER file_size_li;
    if (!GetFileSizeEx(hFile, &file_size_li) || file_size_li.QuadPart < 12) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"File is too small to be a valid WAV.");
        return false;
    }
    if (file_size_li.QuadPart > 512LL * 1024 * 1024) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"WAV file exceeds 512 MB limit.");
        return false;
    }

    uint8_t riff_hdr[12];
    DWORD bytes_read = 0;
    if (!ReadFile(hFile, riff_hdr, 12, &bytes_read, NULL) || bytes_read != 12) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"Failed to read RIFF header.");
        return false;
    }

    if (memcmp(riff_hdr, "RIFF", 4) != 0 || memcmp(riff_hdr + 8, "WAVE", 4) != 0) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"Not a valid RIFF/WAVE file.");
        return false;
    }

    bool has_fmt = false;
    bool has_data = false;
    uint32_t data_offset = 0;
    uint32_t data_size = 0;

    for (;;) {
        uint8_t chunk_hdr[8];
        if (!ReadFile(hFile, chunk_hdr, 8, &bytes_read, NULL) || bytes_read < 8) {
            break;
        }
        uint32_t chunk_size = read_u32_le(chunk_hdr + 4);
        /* Chunks are word-aligned (padded to even byte count). */
        uint32_t padded_size = chunk_size + (chunk_size & 1U);

        if (memcmp(chunk_hdr, "fmt ", 4) == 0) {
            if (chunk_size < 16) {
                CloseHandle(hFile);
                set_err(err_buf, err_cap, L"Invalid fmt chunk size.");
                return false;
            }
            uint32_t to_read = chunk_size;
            if (to_read > sizeof(WAVEFORMATEXTENSIBLE)) {
                to_read = sizeof(WAVEFORMATEXTENSIBLE);
            }
            uint8_t fmt_buf[sizeof(WAVEFORMATEXTENSIBLE)];
            memset(fmt_buf, 0, sizeof(fmt_buf));
            if (!ReadFile(hFile, fmt_buf, to_read, &bytes_read, NULL) || bytes_read != to_read) {
                CloseHandle(hFile);
                set_err(err_buf, err_cap, L"Failed to read fmt chunk.");
                return false;
            }
            memcpy(&out_wav->fmt_ext, fmt_buf, to_read);
            if (out_wav->fmt_ext.Format.wFormatTag == WAVE_FORMAT_PCM) {
                out_wav->fmt_ext.Format.cbSize = 0;
            }
            if (padded_size > to_read) {
                LARGE_INTEGER skip;
                skip.QuadPart = (LONGLONG)(padded_size - to_read);
                SetFilePointerEx(hFile, skip, NULL, FILE_CURRENT);
            }
            has_fmt = true;
        } else if (memcmp(chunk_hdr, "data", 4) == 0) {
            LARGE_INTEGER cur_pos;
            LARGE_INTEGER zero = {0};
            SetFilePointerEx(hFile, zero, &cur_pos, FILE_CURRENT);
            data_offset = (uint32_t)cur_pos.QuadPart;
            data_size = chunk_size;
            has_data = true;
            break;
        } else {
            LARGE_INTEGER skip;
            skip.QuadPart = (LONGLONG)padded_size;
            if (!SetFilePointerEx(hFile, skip, NULL, FILE_CURRENT)) {
                break;
            }
        }
    }

    if (!has_fmt || !has_data) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"Missing fmt or data chunk in WAV file.");
        return false;
    }

    if (!is_supported_format(&out_wav->fmt_ext) ||
        out_wav->fmt_ext.Format.nChannels == 0 ||
        out_wav->fmt_ext.Format.nSamplesPerSec == 0 ||
        out_wav->fmt_ext.Format.nBlockAlign == 0) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"Unsupported WAV encoding (only PCM 8/16/24/32-bit or IEEE 32-bit float supported).");
        return false;
    }

    /* Clamp data_size to remaining bytes in file in case of truncated header. */
    uint64_t remaining = (uint64_t)file_size_li.QuadPart - (uint64_t)data_offset;
    if (data_size > remaining) {
        data_size = (uint32_t)remaining;
    }
    /* Align to block boundary. */
    uint16_t align = out_wav->fmt_ext.Format.nBlockAlign;
    data_size -= (data_size % align);

    if (data_size == 0) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"WAV file contains no audio samples.");
        return false;
    }

    uint8_t *pcm = (uint8_t *)malloc(data_size);
    if (!pcm) {
        CloseHandle(hFile);
        set_err(err_buf, err_cap, L"Out of memory loading WAV data.");
        return false;
    }

    LARGE_INTEGER seek_pos;
    seek_pos.QuadPart = (LONGLONG)data_offset;
    SetFilePointerEx(hFile, seek_pos, NULL, FILE_BEGIN);

    uint32_t total_read = 0;
    while (total_read < data_size) {
        DWORD chunk = 0;
        uint32_t want = data_size - total_read;
        if (!ReadFile(hFile, pcm + total_read, want, &chunk, NULL) || chunk == 0) {
            break;
        }
        total_read += chunk;
    }
    CloseHandle(hFile);

    total_read -= (total_read % align);
    if (total_read == 0) {
        free(pcm);
        set_err(err_buf, err_cap, L"Failed to read audio samples.");
        return false;
    }

    out_wav->data_offset = data_offset;
    out_wav->data_size = total_read;
    out_wav->pcm_data = pcm;
    out_wav->duration_sec = (double)total_read /
                            (double)(out_wav->fmt_ext.Format.nSamplesPerSec * align);
    wcsncpy(out_wav->file_path, path, MAX_PATH - 1);
    out_wav->file_path[MAX_PATH - 1] = L'\0';

    return true;
}

void wav_free(WavFile *wav) {
    if (!wav) return;
    free(wav->pcm_data);
    memset(wav, 0, sizeof(*wav));
}

static float read_sample_mono(const uint8_t *frame, uint16_t channels, uint16_t bps, bool is_float) {
    float sum = 0.0f;
    uint16_t bytes_per_sample = bps / 8;

    for (uint16_t ch = 0; ch < channels; ch++) {
        const uint8_t *s = frame + ch * bytes_per_sample;
        float val = 0.0f;
        if (is_float && bps == 32) {
            memcpy(&val, s, sizeof(float));
        } else if (bps == 8) {
            val = ((int)s[0] - 128) / 128.0f;
        } else if (bps == 16) {
            int16_t v = (int16_t)read_u16_le(s);
            val = v / 32768.0f;
        } else if (bps == 24) {
            int32_t v = (int32_t)(s[0] | (s[1] << 8) | (s[2] << 16));
            if (v & 0x800000) v |= ~0xFFFFFF;
            val = v / 8388608.0f;
        } else if (bps == 32) {
            int32_t v = (int32_t)read_u32_le(s);
            val = (float)((double)v / 2147483648.0);
        }
        if (val > 1.0f) val = 1.0f;
        if (val < -1.0f) val = -1.0f;
        sum += val;
    }
    return sum / (float)channels;
}

void wav_compute_peaks(const WavFile *wav, WavPeak *out_peaks, int num_bins) {
    if (!wav || !wav->pcm_data || !out_peaks || num_bins <= 0) return;

    uint16_t align = wav->fmt_ext.Format.nBlockAlign;
    uint16_t channels = wav->fmt_ext.Format.nChannels;
    uint16_t bps = wav->fmt_ext.Format.wBitsPerSample;
    bool is_float = (wav->fmt_ext.Format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                    (wav->fmt_ext.Format.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                     memcmp(&wav->fmt_ext.SubFormat, &GUID_SUBTYPE_IEEE_FLOAT, sizeof(GUID)) == 0);

    uint32_t total_frames = wav->data_size / align;
    if (total_frames == 0) {
        memset(out_peaks, 0, sizeof(WavPeak) * (size_t)num_bins);
        return;
    }

    for (int i = 0; i < num_bins; i++) {
        uint32_t start = (uint32_t)(((uint64_t)i * total_frames) / (uint64_t)num_bins);
        uint32_t end = (uint32_t)(((uint64_t)(i + 1) * total_frames) / (uint64_t)num_bins);
        if (end <= start) end = start + 1;
        if (end > total_frames) end = total_frames;

        /* Stride if a bin spans thousands of frames so peak computation stays instant. */
        uint32_t span = end - start;
        uint32_t step = (span > 256) ? (span / 256) : 1;

        float mn = 1.0f;
        float mx = -1.0f;
        for (uint32_t f = start; f < end; f += step) {
            float v = read_sample_mono(wav->pcm_data + (size_t)f * align, channels, bps, is_float);
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        out_peaks[i].min_val = mn;
        out_peaks[i].max_val = mx;
    }
}

const wchar_t *wav_format_name(const WavFile *wav) {
    if (!wav) return L"Unknown";
    uint16_t tag = wav->fmt_ext.Format.wFormatTag;
    if (tag == WAVE_FORMAT_PCM) return L"PCM";
    if (tag == WAVE_FORMAT_IEEE_FLOAT) return L"IEEE Float";
    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (memcmp(&wav->fmt_ext.SubFormat, &GUID_SUBTYPE_PCM, sizeof(GUID)) == 0) {
            return L"PCM (Ext)";
        }
        if (memcmp(&wav->fmt_ext.SubFormat, &GUID_SUBTYPE_IEEE_FLOAT, sizeof(GUID)) == 0) {
            return L"IEEE Float (Ext)";
        }
    }
    return L"Unknown";
}
