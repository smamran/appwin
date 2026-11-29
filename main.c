#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "resource.h"
#include "wav.h"
#include "player.h"

#define SEEK_SLIDER_MAX 1000

typedef struct AppState {
    HWND hwnd;
    HWND btn_open;
    HWND btn_play;
    HWND btn_stop;
    HWND chk_loop;
    HWND btn_mute;
    HWND slider_seek;
    HWND slider_vol;
    HWND lbl_title;
    HWND lbl_info;
    HWND lbl_time;
    HWND lbl_vol;

    HFONT font_normal;
    HFONT font_title;

    WavFile wav;
    bool has_wav;
    AudioPlayer player;

    WavPeak *peaks;
    int num_peaks;
    RECT wave_rect;

    bool dragging_seek;
    bool dragging_wave;
    int dpi;
} AppState;

static AppState g_app;

static int scale_px(int px) {
    return MulDiv(px, g_app.dpi, 96);
}

static void format_time(double sec, wchar_t *buf, size_t cap) {
    if (sec < 0.0) sec = 0.0;
    int total = (int)(sec + 0.5);
    int hrs = total / 3600;
    int mins = (total % 3600) / 60;
    int secs = total % 60;
    if (hrs > 0) {
        _snwprintf(buf, cap, L"%d:%02d:%02d", hrs, mins, secs);
    } else {
        _snwprintf(buf, cap, L"%02d:%02d", mins, secs);
    }
    buf[cap - 1] = L'\0';
}

static void rebuild_peaks(void) {
    int width = g_app.wave_rect.right - g_app.wave_rect.left;
    if (width < 16) width = 16;

    free(g_app.peaks);
    g_app.peaks = NULL;
    g_app.num_peaks = 0;

    if (!g_app.has_wav) return;

    /* One bin per 2 pixels for crisp bars. */
    int bins = width / 2;
    if (bins < 32) bins = 32;
    if (bins > 2048) bins = 2048;

    g_app.peaks = (WavPeak *)calloc((size_t)bins, sizeof(WavPeak));
    if (g_app.peaks) {
        g_app.num_peaks = bins;
        wav_compute_peaks(&g_app.wav, g_app.peaks, bins);
    }
}

static void update_transport_ui(void) {
    PlayerState st = player_get_state(&g_app.player);
    EnableWindow(g_app.btn_play, g_app.has_wav);
    EnableWindow(g_app.btn_stop, g_app.has_wav && st != PLAYER_STOPPED);
    EnableWindow(g_app.slider_seek, g_app.has_wav);

    if (st == PLAYER_PLAYING) {
        SetWindowTextW(g_app.btn_play, L"Pause");
    } else {
        SetWindowTextW(g_app.btn_play, L"Play");
    }

    SetWindowTextW(g_app.btn_mute, g_app.player.muted ? L"Unmute" : L"Mute");

    wchar_t vbuf[16];
    _snwprintf(vbuf, 16, L"%d%%", g_app.player.volume);
    vbuf[15] = L'\0';
    SetWindowTextW(g_app.lbl_vol, vbuf);
}

static void update_time_and_seek_ui(void) {
    double pos = g_app.has_wav ? player_get_position_sec(&g_app.player) : 0.0;
    double dur = g_app.has_wav ? player_get_duration_sec(&g_app.player) : 0.0;

    wchar_t cur_s[32], dur_s[32], full_s[72];
    format_time(pos, cur_s, 32);
    format_time(dur, dur_s, 32);
    _snwprintf(full_s, 72, L"%s / %s", cur_s, dur_s);
    full_s[71] = L'\0';
    SetWindowTextW(g_app.lbl_time, full_s);

    if (!g_app.dragging_seek) {
        int slider_pos = 0;
        if (dur > 0.0) {
            slider_pos = (int)((pos / dur) * SEEK_SLIDER_MAX + 0.5);
            if (slider_pos < 0) slider_pos = 0;
            if (slider_pos > SEEK_SLIDER_MAX) slider_pos = SEEK_SLIDER_MAX;
        }
        SendMessageW(g_app.slider_seek, TBM_SETPOS, TRUE, (LPARAM)slider_pos);
    }
}

static void invalidate_waveform(void) {
    InvalidateRect(g_app.hwnd, &g_app.wave_rect, FALSE);
}

static void load_wav_path(const wchar_t *path, bool auto_play) {
    wchar_t err[256] = {0};
    WavFile next_wav;

    if (!wav_load(path, &next_wav, err, 256)) {
        MessageBoxW(g_app.hwnd, err[0] ? err : L"Failed to load WAV file.",
                    L"WAV Player Error", MB_ICONERROR | MB_OK);
        return;
    }

    player_unload(&g_app.player);
    if (g_app.has_wav) {
        wav_free(&g_app.wav);
        g_app.has_wav = false;
    }

    g_app.wav = next_wav;
    g_app.has_wav = true;

    if (!player_load(&g_app.player, &g_app.wav, err, 256)) {
        wav_free(&g_app.wav);
        g_app.has_wav = false;
        MessageBoxW(g_app.hwnd, err[0] ? err : L"Failed to open audio device.",
                    L"WAV Player Error", MB_ICONERROR | MB_OK);
        SetWindowTextW(g_app.lbl_title, L"No file loaded");
        SetWindowTextW(g_app.lbl_info, L"Drop a .wav file here or click Open...");
        rebuild_peaks();
        update_transport_ui();
        update_time_and_seek_ui();
        invalidate_waveform();
        return;
    }

    const wchar_t *filename = wcsrchr(g_app.wav.file_path, L'\\');
    if (!filename) filename = wcsrchr(g_app.wav.file_path, L'/');
    filename = filename ? (filename + 1) : g_app.wav.file_path;

    SetWindowTextW(g_app.lbl_title, filename);

    wchar_t win_title[MAX_PATH + 32];
    _snwprintf(win_title, MAX_PATH + 32, L"%s - WAV Player", filename);
    win_title[MAX_PATH + 31] = L'\0';
    SetWindowTextW(g_app.hwnd, win_title);

    const WAVEFORMATEX *wf = &g_app.wav.fmt_ext.Format;
    wchar_t info[160];
    _snwprintf(info, 160, L"%lu Hz  \x2022  %u-bit  \x2022  %s  \x2022  %s",
               (unsigned long)wf->nSamplesPerSec,
               (unsigned)wf->wBitsPerSample,
               wf->nChannels == 1 ? L"Mono" : (wf->nChannels == 2 ? L"Stereo" : L"Multi-ch"),
               wav_format_name(&g_app.wav));
    info[159] = L'\0';
    SetWindowTextW(g_app.lbl_info, info);

    rebuild_peaks();
    if (auto_play) {
        player_play(&g_app.player);
    }
    update_transport_ui();
    update_time_and_seek_ui();
    invalidate_waveform();
}

static void open_file_dialog(void) {
    wchar_t path[MAX_PATH] = {0};
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_app.hwnd;
    ofn.lpstrFilter = L"WAV Audio Files (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrTitle = L"Open WAV Audio File";

    if (GetOpenFileNameW(&ofn)) {
        load_wav_path(path, true);
    }
}

static void toggle_play_pause(void) {
    if (!g_app.has_wav) return;
    PlayerState st = player_get_state(&g_app.player);
    if (st == PLAYER_PLAYING) {
        player_pause(&g_app.player);
    } else {
        player_play(&g_app.player);
    }
    update_transport_ui();
}

static void stop_playback(void) {
    if (!g_app.has_wav) return;
    player_stop(&g_app.player);
    update_transport_ui();
    update_time_and_seek_ui();
    invalidate_waveform();
}

static void toggle_mute(void) {
    player_set_muted(&g_app.player, !g_app.player.muted);
    update_transport_ui();
}

static void seek_from_wave_x(int x) {
    if (!g_app.has_wav) return;
    int left = g_app.wave_rect.left;
    int width = g_app.wave_rect.right - left;
    if (width <= 0) return;
    double frac = (double)(x - left) / (double)width;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    player_seek(&g_app.player, frac * player_get_duration_sec(&g_app.player));
    update_time_and_seek_ui();
    invalidate_waveform();
}

static void layout_controls(int cw, int ch) {
    int pad = scale_px(14);
    int title_h = scale_px(24);
    int info_h = scale_px(18);
    int seek_h = scale_px(28);
    int btn_h = scale_px(30);
    int gap = scale_px(8);

    int y = pad;
    MoveWindow(g_app.lbl_title, pad, y, cw - 2 * pad, title_h, TRUE);
    y += title_h + scale_px(2);

    MoveWindow(g_app.lbl_info, pad, y, cw - 2 * pad, info_h, TRUE);
    y += info_h + gap;

    int bottom_reserved = pad + btn_h + gap + seek_h + gap;
    int wave_h = ch - y - bottom_reserved;
    if (wave_h < scale_px(70)) wave_h = scale_px(70);

    g_app.wave_rect.left = pad;
    g_app.wave_rect.top = y;
    g_app.wave_rect.right = cw - pad;
    g_app.wave_rect.bottom = y + wave_h;

    y += wave_h + gap;

    int time_w = scale_px(110);
    MoveWindow(g_app.slider_seek, pad, y, cw - 2 * pad - time_w - gap, seek_h, TRUE);
    MoveWindow(g_app.lbl_time, cw - pad - time_w, y + scale_px(5), time_w, scale_px(20), TRUE);
    y += seek_h + gap;

    int x = pad;
    int w_open = scale_px(72);
    int w_play = scale_px(72);
    int w_stop = scale_px(62);
    int w_loop = scale_px(58);

    MoveWindow(g_app.btn_open, x, y, w_open, btn_h, TRUE);
    x += w_open + gap;
    MoveWindow(g_app.btn_play, x, y, w_play, btn_h, TRUE);
    x += w_play + gap;
    MoveWindow(g_app.btn_stop, x, y, w_stop, btn_h, TRUE);
    x += w_stop + gap + scale_px(4);
    MoveWindow(g_app.chk_loop, x, y + scale_px(4), w_loop, scale_px(22), TRUE);
    int left_end = x + w_loop;

    int w_vol_lbl = scale_px(38);
    int w_vol_sld = scale_px(110);
    int w_mute = scale_px(64);
    int rx = cw - pad;

    /* Shrink volume slider if window is narrow so Mute never overlaps Loop. */
    int min_mute_x = left_end + gap;
    int avail_for_vol = (rx - w_vol_lbl - scale_px(4) - gap - w_mute) - min_mute_x;
    if (avail_for_vol < w_vol_sld) {
        w_vol_sld = avail_for_vol;
        if (w_vol_sld < scale_px(48)) w_vol_sld = scale_px(48);
    }

    MoveWindow(g_app.lbl_vol, rx - w_vol_lbl, y + scale_px(6), w_vol_lbl, scale_px(20), TRUE);
    rx -= (w_vol_lbl + scale_px(4));
    MoveWindow(g_app.slider_vol, rx - w_vol_sld, y + scale_px(1), w_vol_sld, btn_h, TRUE);
    rx -= (w_vol_sld + gap);
    MoveWindow(g_app.btn_mute, rx - w_mute, y, w_mute, btn_h, TRUE);

    rebuild_peaks();
    invalidate_waveform();
}

static void paint_waveform(HDC hdc) {
    RECT rc = g_app.wave_rect;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    HDC memdc = CreateCompatibleDC(hdc);
    HBITMAP membmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldbmp = SelectObject(memdc, membmp);

    /* Dark slate canvas background */
    HBRUSH bg_brush = CreateSolidBrush(RGB(18, 24, 38));
    RECT local_rc = {0, 0, w, h};
    FillRect(memdc, &local_rc, bg_brush);
    DeleteObject(bg_brush);

    /* Subtle border */
    HPEN border_pen = CreatePen(PS_SOLID, 1, RGB(45, 58, 82));
    HGDIOBJ oldpen = SelectObject(memdc, border_pen);
    HGDIOBJ oldbrush = SelectObject(memdc, GetStockObject(NULL_BRUSH));
    Rectangle(memdc, 0, 0, w, h);

    int mid_y = h / 2;

    /* Center zero-line */
    HPEN zero_pen = CreatePen(PS_SOLID, 1, RGB(36, 48, 70));
    SelectObject(memdc, zero_pen);
    MoveToEx(memdc, 1, mid_y, NULL);
    LineTo(memdc, w - 1, mid_y);
    DeleteObject(zero_pen);

    if (!g_app.has_wav || !g_app.peaks || g_app.num_peaks <= 0) {
        SetBkMode(memdc, TRANSPARENT);
        SetTextColor(memdc, RGB(148, 163, 184));
        HGDIOBJ oldfont = SelectObject(memdc, g_app.font_normal);
        DrawTextW(memdc, L"Drop a .wav file here or click Open...", -1,
                  &local_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(memdc, oldfont);
    } else {
        double dur = player_get_duration_sec(&g_app.player);
        double pos = player_get_position_sec(&g_app.player);
        double progress = (dur > 0.0) ? (pos / dur) : 0.0;
        if (progress < 0.0) progress = 0.0;
        if (progress > 1.0) progress = 1.0;

        int playhead_x = (int)(progress * (w - 2)) + 1;
        int usable_h = (h - 12) / 2;
        if (usable_h < 4) usable_h = 4;

        HBRUSH played_br = CreateSolidBrush(RGB(56, 189, 248));
        HBRUSH unplayed_br = CreateSolidBrush(RGB(71, 85, 105));

        for (int i = 0; i < g_app.num_peaks; i++) {
            int x0 = 1 + (i * (w - 2)) / g_app.num_peaks;
            int x1 = 1 + ((i + 1) * (w - 2)) / g_app.num_peaks;
            if (x1 <= x0) x1 = x0 + 1;
            int bar_w = x1 - x0;
            if (bar_w > 2) bar_w -= 1;

            float mx = g_app.peaks[i].max_val;
            float mn = g_app.peaks[i].min_val;
            if (mx < 0.0f) mx = 0.0f;
            if (mn > 0.0f) mn = 0.0f;

            int top_y = mid_y - (int)(mx * usable_h);
            int bot_y = mid_y - (int)(mn * usable_h);
            if (bot_y <= top_y) bot_y = top_y + 1;

            RECT bar = {x0, top_y, x0 + bar_w, bot_y};
            FillRect(memdc, &bar, (x0 <= playhead_x) ? played_br : unplayed_br);
        }

        DeleteObject(played_br);
        DeleteObject(unplayed_br);

        /* Playhead line */
        HPEN head_pen = CreatePen(PS_SOLID, 2, RGB(248, 250, 252));
        SelectObject(memdc, head_pen);
        MoveToEx(memdc, playhead_x, 2, NULL);
        LineTo(memdc, playhead_x, h - 2);
        DeleteObject(head_pen);
    }

    SelectObject(memdc, oldbrush);
    SelectObject(memdc, oldpen);
    DeleteObject(border_pen);

    BitBlt(hdc, rc.left, rc.top, w, h, memdc, 0, 0, SRCCOPY);
    SelectObject(memdc, oldbmp);
    DeleteObject(membmp);
    DeleteDC(memdc);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_app.hwnd = hwnd;
        HDC hdc = GetDC(hwnd);
        g_app.dpi = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(hwnd, hdc);
        if (g_app.dpi <= 0) g_app.dpi = 96;

        g_app.font_normal = CreateFontW(
            -MulDiv(9, g_app.dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        g_app.font_title = CreateFontW(
            -MulDiv(12, g_app.dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        g_app.lbl_title = CreateWindowW(L"STATIC", L"No file loaded",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS,
            0, 0, 100, 20, hwnd, (HMENU)IDC_LBL_TITLE, NULL, NULL);
        g_app.lbl_info = CreateWindowW(L"STATIC", L"Drop a .wav file here or click Open...",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 100, 20, hwnd, (HMENU)IDC_LBL_INFO, NULL, NULL);
        g_app.lbl_time = CreateWindowW(L"STATIC", L"00:00 / 00:00",
            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_NOPREFIX,
            0, 0, 100, 20, hwnd, (HMENU)IDC_LBL_TIME, NULL, NULL);
        g_app.lbl_vol = CreateWindowW(L"STATIC", L"85%",
            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_NOPREFIX,
            0, 0, 40, 20, hwnd, (HMENU)IDC_LBL_VOL, NULL, NULL);

        g_app.btn_open = CreateWindowW(L"BUTTON", L"Open...",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 76, 30, hwnd, (HMENU)IDC_BTN_OPEN, NULL, NULL);
        g_app.btn_play = CreateWindowW(L"BUTTON", L"Play",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 76, 30, hwnd, (HMENU)IDC_BTN_PLAY, NULL, NULL);
        g_app.btn_stop = CreateWindowW(L"BUTTON", L"Stop",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 66, 30, hwnd, (HMENU)IDC_BTN_STOP, NULL, NULL);
        g_app.chk_loop = CreateWindowW(L"BUTTON", L"Loop",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            0, 0, 62, 22, hwnd, (HMENU)IDC_CHK_LOOP, NULL, NULL);
        g_app.btn_mute = CreateWindowW(L"BUTTON", L"Mute",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 64, 30, hwnd, (HMENU)IDC_BTN_MUTE, NULL, NULL);

        g_app.slider_seek = CreateWindowW(TRACKBAR_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0, 0, 200, 28, hwnd, (HMENU)IDC_SLIDER_SEEK, NULL, NULL);
        SendMessageW(g_app.slider_seek, TBM_SETRANGE, TRUE, MAKELONG(0, SEEK_SLIDER_MAX));

        g_app.slider_vol = CreateWindowW(TRACKBAR_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0, 0, 110, 28, hwnd, (HMENU)IDC_SLIDER_VOL, NULL, NULL);
        SendMessageW(g_app.slider_vol, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
        SendMessageW(g_app.slider_vol, TBM_SETPOS, TRUE, 85);

        HWND ctrls[] = {
            g_app.lbl_info, g_app.lbl_time, g_app.lbl_vol,
            g_app.btn_open, g_app.btn_play, g_app.btn_stop,
            g_app.chk_loop, g_app.btn_mute
        };
        for (size_t i = 0; i < sizeof(ctrls) / sizeof(ctrls[0]); i++) {
            SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)g_app.font_normal, TRUE);
        }
        SendMessageW(g_app.lbl_title, WM_SETFONT, (WPARAM)g_app.font_title, TRUE);

        player_init(&g_app.player, hwnd, WM_APP_PLAY_DONE);
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, TIMER_UI_UPDATE, 40, NULL);
        update_transport_ui();
        return 0;
    }

    case WM_SIZE: {
        layout_controls(LOWORD(lParam), HIWORD(lParam));
        return 0;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        mmi->ptMinTrackSize.x = scale_px(580);
        mmi->ptMinTrackSize.y = scale_px(300);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint_waveform(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lParam);
        int y = (short)HIWORD(lParam);
        POINT pt = {x, y};
        if (g_app.has_wav && PtInRect(&g_app.wave_rect, pt)) {
            g_app.dragging_wave = true;
            SetCapture(hwnd);
            seek_from_wave_x(x);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (g_app.dragging_wave) {
            int x = (short)LOWORD(lParam);
            seek_from_wave_x(x);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (g_app.dragging_wave) {
            g_app.dragging_wave = false;
            ReleaseCapture();
        }
        return 0;
    }

    case WM_HSCROLL: {
        HWND src = (HWND)lParam;
        int code = LOWORD(wParam);
        if (src == g_app.slider_seek && g_app.has_wav) {
            if (code == TB_THUMBTRACK) {
                g_app.dragging_seek = true;
                int pos = (int)SendMessageW(g_app.slider_seek, TBM_GETPOS, 0, 0);
                double target = ((double)pos / SEEK_SLIDER_MAX) *
                                player_get_duration_sec(&g_app.player);
                wchar_t cur_s[32], dur_s[32], full_s[72];
                format_time(target, cur_s, 32);
                format_time(player_get_duration_sec(&g_app.player), dur_s, 32);
                _snwprintf(full_s, 72, L"%s / %s", cur_s, dur_s);
                full_s[71] = L'\0';
                SetWindowTextW(g_app.lbl_time, full_s);
            } else if (code == TB_ENDTRACK || code == TB_THUMBPOSITION ||
                       code == TB_PAGEUP || code == TB_PAGEDOWN ||
                       code == TB_LINEUP || code == TB_LINEDOWN) {
                g_app.dragging_seek = false;
                int pos = (int)SendMessageW(g_app.slider_seek, TBM_GETPOS, 0, 0);
                double target = ((double)pos / SEEK_SLIDER_MAX) *
                                player_get_duration_sec(&g_app.player);
                player_seek(&g_app.player, target);
                update_time_and_seek_ui();
                invalidate_waveform();
            }
        } else if (src == g_app.slider_vol) {
            int vol = (int)SendMessageW(g_app.slider_vol, TBM_GETPOS, 0, 0);
            player_set_volume(&g_app.player, vol);
            update_transport_ui();
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        switch (id) {
        case IDC_BTN_OPEN:
            open_file_dialog();
            break;
        case IDC_BTN_PLAY:
            toggle_play_pause();
            break;
        case IDC_BTN_STOP:
            stop_playback();
            break;
        case IDC_CHK_LOOP: {
            LRESULT checked = SendMessageW(g_app.chk_loop, BM_GETCHECK, 0, 0);
            player_set_loop(&g_app.player, checked == BST_CHECKED);
            break;
        }
        case IDC_BTN_MUTE:
            toggle_mute();
            break;
        }
        return 0;
    }

    case WM_DROPFILES: {
        HDROP hDrop = (HDROP)wParam;
        wchar_t path[MAX_PATH] = {0};
        if (DragQueryFileW(hDrop, 0, path, MAX_PATH) > 0) {
            load_wav_path(path, true);
        }
        DragFinish(hDrop);
        return 0;
    }

    case WM_TIMER: {
        if (wParam == TIMER_UI_UPDATE && g_app.has_wav) {
            if (player_get_state(&g_app.player) == PLAYER_PLAYING) {
                update_time_and_seek_ui();
                invalidate_waveform();
            }
        }
        return 0;
    }

    case WM_APP_PLAY_DONE: {
        update_transport_ui();
        update_time_and_seek_ui();
        invalidate_waveform();
        return 0;
    }

    case WM_DESTROY: {
        KillTimer(hwnd, TIMER_UI_UPDATE);
        player_destroy(&g_app.player);
        if (g_app.has_wav) {
            wav_free(&g_app.wav);
            g_app.has_wav = false;
        }
        free(g_app.peaks);
        g_app.peaks = NULL;
        if (g_app.font_normal) DeleteObject(g_app.font_normal);
        if (g_app.font_title) DeleteObject(g_app.font_title);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool handle_shortcut(const MSG *msg) {
    if (msg->message != WM_KEYDOWN) return false;

    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    switch (msg->wParam) {
    case 'O':
        if (ctrl) {
            open_file_dialog();
            return true;
        }
        break;
    case VK_SPACE:
        toggle_play_pause();
        return true;
    case 'S':
        if (!ctrl) {
            stop_playback();
            return true;
        }
        break;
    case 'M':
        if (!ctrl) {
            toggle_mute();
            return true;
        }
        break;
    case VK_LEFT:
        if (g_app.has_wav) {
            double pos = player_get_position_sec(&g_app.player);
            player_seek(&g_app.player, pos - 5.0);
            update_time_and_seek_ui();
            invalidate_waveform();
            return true;
        }
        break;
    case VK_RIGHT:
        if (g_app.has_wav) {
            double pos = player_get_position_sec(&g_app.player);
            player_seek(&g_app.player, pos + 5.0);
            update_time_and_seek_ui();
            invalidate_waveform();
            return true;
        }
        break;
    case VK_UP: {
        int vol = g_app.player.volume + 5;
        if (vol > 100) vol = 100;
        player_set_volume(&g_app.player, vol);
        SendMessageW(g_app.slider_vol, TBM_SETPOS, TRUE, vol);
        update_transport_ui();
        return true;
    }
    case VK_DOWN: {
        int vol = g_app.player.volume - 5;
        if (vol < 0) vol = 0;
        player_set_volume(&g_app.player, vol);
        SendMessageW(g_app.slider_vol, TBM_SETPOS, TRUE, vol);
        update_transport_ui();
        return true;
    }
    }
    return false;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                    LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON),
                                   IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PureWinWavPlayerClass";

    if (!RegisterClassExW(&wc)) {
        return 1;
    }

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"WAV Player",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 680, 380,
        NULL, NULL, hInstance, NULL);
    if (!hwnd) {
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    /* Load file if passed via command line. */
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc >= 2 && argv[1][0] != L'\0') {
            load_wav_path(argv[1], true);
        }
        LocalFree(argv);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (handle_shortcut(&msg)) {
            continue;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return (int)msg.wParam;
}
