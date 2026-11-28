/*
 * DNFix - Dell G15 5530 / G16 7630 GPU power-cap (D-Notifier) fix
 *
 * Double-click: installs to %LOCALAPPDATA%\DNFix, adds itself to user
 * autostart (HKCU Run, no admin) and starts the tray watcher.
 *
 * Watcher: polls the enforced GPU power limit via NVML; when the EC's
 * D-Notifier clamps it (25/30/45 W), restores the NVIDIA aux power state
 * to P0 via nvapi64.dll. Re-checks immediately after resume / AC change.
 * Guards: never restores while the GPU is >= 90 C or while the battery is
 * discharging on AC (adapter already over budget).
 *
 * Mechanism credit: AmmarSaleh50/dell-g16-g15-laptop-mode-gpu-cap-fix (MIT).
 * License: MIT
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <powrprof.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>
#include <math.h>

#define APP_NAME     L"DNFix"
#define APP_VER      L"1.2.0"
#define RUN_KEY      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define MUTEX_NAME   L"Local\\DNFixWatcher"
#define WND_CLASS    L"DNFixTrayWnd"
#define UI_CLASS     L"DNFixPanel"
#define WM_TRAY      (WM_APP + 1)
#define WM_STATUS    (WM_APP + 2)
#define WM_SHOWUI    (WM_APP + 3)
#define ID_SHOW      1000
#define ID_FIX       1001
#define ID_LOG       1002
#define ID_UNINST    1003
#define ID_EXIT      1004

#define POLL_MS          500
#define MIN_RESTORE_GAP  1000
#define TEMP_GUARD_C     95
#define FLAP_WINDOW_MS   (10 * 60 * 1000)
#define FLAP_LIMIT       40

/* ================================================================ log */
static wchar_t g_dir[MAX_PATH], g_exe[MAX_PATH], g_log[MAX_PATH];
static CRITICAL_SECTION g_logcs;

static void init_paths(void) {
    wchar_t *la = NULL;
    if (SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &la) == S_OK) {
        swprintf(g_dir, MAX_PATH, L"%s\\%s", la, APP_NAME);
        CoTaskMemFree(la);
    } else {
        GetTempPathW(MAX_PATH, g_dir); wcscat(g_dir, APP_NAME);
    }
    swprintf(g_exe, MAX_PATH, L"%s\\dnfix.exe", g_dir);
    swprintf(g_log, MAX_PATH, L"%s\\dnfix.log", g_dir);
}

static void logmsg(const char *fmt, ...) {
    EnterCriticalSection(&g_logcs);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(g_log, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 1024 * 1024) {
        wchar_t old[MAX_PATH]; swprintf(old, MAX_PATH, L"%s.old", g_log);
        MoveFileExW(g_log, old, MOVEFILE_REPLACE_EXISTING);
    }
    FILE *f = _wfopen(g_log, L"a");
    if (f) {
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
        fputc('\n', f); fclose(f);
    }
    LeaveCriticalSection(&g_logcs);
}

/* ================================================================ NvAPI */
typedef void *(__cdecl *nvapi_QI_t)(unsigned int);
typedef int (__cdecl *NvInit_t)(void);
typedef int (__cdecl *NvEnum_t)(void *h[64], unsigned int *n);
typedef int (__cdecl *NvAux_t)(void *h, unsigned int idx);
static NvEnum_t nvEnum; static NvAux_t nvAux;

static int nvapi_load(void) {
    HMODULE m = LoadLibraryW(L"nvapi64.dll");
    if (!m) { logmsg("HATA: nvapi64.dll yuklenemedi (%lu)", GetLastError()); return 0; }
    nvapi_QI_t qi = (nvapi_QI_t)GetProcAddress(m, "nvapi_QueryInterface");
    if (!qi) { logmsg("HATA: nvapi_QueryInterface yok"); return 0; }
    NvInit_t init = (NvInit_t)qi(0x0150E828u);
    nvEnum = (NvEnum_t)qi(0xE5AC921Fu);
    nvAux  = (NvAux_t)qi(0x48E0847Du);
    if (!init || !nvEnum || !nvAux) { logmsg("HATA: NvAPI fonksiyonu eksik (surucu degismis olabilir)"); return 0; }
    int r = init();
    if (r) { logmsg("HATA: NvAPI_Initialize %d", r); return 0; }
    return 1;
}

/* ================================================================ NVML */
typedef void *nvmlDevice_t;
typedef int (*nvmlInit_t)(void);
typedef int (*nvmlGetHandle_t)(unsigned int, nvmlDevice_t *);
typedef int (*nvmlGetUInt_t)(nvmlDevice_t, unsigned int *);
typedef int (*nvmlGetTemp_t)(nvmlDevice_t, int, unsigned int *);
static nvmlDevice_t g_dev;
static nvmlGetUInt_t nvEnforced, nvDefault, nvUsage;
static nvmlGetTemp_t nvTemp;

static int nvml_load(void) {
    HMODULE m = LoadLibraryW(L"nvml.dll");
    if (!m) m = LoadLibraryW(L"C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");
    if (!m) { logmsg("HATA: nvml.dll yuklenemedi"); return 0; }
    nvmlInit_t init = (nvmlInit_t)GetProcAddress(m, "nvmlInit_v2");
    nvmlGetHandle_t gh = (nvmlGetHandle_t)GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2");
    nvEnforced = (nvmlGetUInt_t)GetProcAddress(m, "nvmlDeviceGetEnforcedPowerLimit");
    nvDefault  = (nvmlGetUInt_t)GetProcAddress(m, "nvmlDeviceGetPowerManagementDefaultLimit");
    nvUsage    = (nvmlGetUInt_t)GetProcAddress(m, "nvmlDeviceGetPowerUsage");
    nvTemp     = (nvmlGetTemp_t)GetProcAddress(m, "nvmlDeviceGetTemperature");
    if (!init || !gh || !nvEnforced) { logmsg("HATA: NVML fonksiyonu eksik"); return 0; }
    if (init() || gh(0, &g_dev)) { logmsg("HATA: NVML init/handle"); return 0; }
    return 1;
}

static double read_limit(void)   { unsigned v; return (nvEnforced && !nvEnforced(g_dev, &v)) ? v / 1000.0 : 0; }
static double read_default(void) { unsigned v; return (nvDefault && !nvDefault(g_dev, &v)) ? v / 1000.0 : 0; }
static double read_usage(void)   { unsigned v; return (nvUsage && !nvUsage(g_dev, &v)) ? v / 1000.0 : 0; }
static int read_temp(void)       { unsigned v; return (nvTemp && !nvTemp(g_dev, 0, &v)) ? (int)v : -1; }

/* ================================================================ battery guard */
static int ac_overdraw(long *rate_mw) {
    SYSTEM_POWER_STATUS ps;
    if (!GetSystemPowerStatus(&ps) || ps.ACLineStatus != 1) return 0;
    SYSTEM_BATTERY_STATE bs;
    if (CallNtPowerInformation(SystemBatteryState, NULL, 0, &bs, sizeof bs) != 0) return 0;
    if (rate_mw) *rate_mw = (long)bs.Rate;
    return bs.BatteryPresent && bs.Discharging && (long)bs.Rate < -5000;
}

/* ================================================================ watcher state */
enum { ST_OK, ST_GUARD_TEMP, ST_GUARD_BATT, ST_CAPPED, ST_NOGPU };

static HWND g_wnd, g_ui;
static HANDLE g_wake, g_stop;
static volatile LONG g_restores;
static volatile double g_cur_limit, g_cur_draw, g_max_seen;
static volatile int g_cur_temp, g_state = ST_NOGPU;
static double g_floor = 100.0;
static DWORD g_hist[256]; static int g_hist_n;
static CRITICAL_SECTION g_fixcs;

static int flap_count(DWORD now) {
    int c = 0;
    for (int i = 0; i < g_hist_n && i < 256; i++) if (now - g_hist[i] < FLAP_WINDOW_MS) c++;
    return c;
}

static int do_restore(const char *why) {
    EnterCriticalSection(&g_fixcs);
    void *h[64] = {0}; unsigned n = 0;
    if (nvEnum(h, &n) || n == 0) { logmsg("HATA: GPU listelenemedi"); LeaveCriticalSection(&g_fixcs); return 0; }
    double before = read_limit();
    for (unsigned i = 0; i < n; i++) nvAux(h[i], 99);
    double after = before;
    for (int i = 0; i < 20; i++) { Sleep(50); after = read_limit(); if (after >= g_floor) break; }
    DWORD now = GetTickCount();
    g_hist[g_hist_n++ % 256] = now;
    InterlockedIncrement(&g_restores);
    logmsg("%s: %.0f W -> %.0f W %s (son 10 dk: %d)", why, before, after,
           after >= g_floor ? "OK" : "BASARISIZ", flap_count(now));
    LeaveCriticalSection(&g_fixcs);
    return after >= g_floor;
}

static DWORD WINAPI watch_thread(LPVOID p) {
    (void)p;
    DWORD last = 0; double last_logged = -1; DWORD last_log_t = 0;
    HANDLE hs[2] = {g_stop, g_wake};
    for (;;) {
        DWORD wait = WaitForMultipleObjects(2, hs, FALSE, POLL_MS);
        if (wait == WAIT_OBJECT_0) break;
        double lim = read_limit(); int t = read_temp();
        g_cur_limit = lim; g_cur_temp = t; g_cur_draw = read_usage();
        if (lim > g_max_seen) g_max_seen = lim;
        DWORD now = GetTickCount();
        if (lim > 0 && fabs(lim - last_logged) >= 10 && now - last_log_t > 60000) {
            logmsg("limit %.0f W, sicaklik %d C", lim, t); last_logged = lim; last_log_t = now;
        }
        int st = lim <= 0 ? ST_NOGPU : ST_OK;
        if (lim > 0 && lim < g_floor) {
            long rate = 0;
            DWORD gap = flap_count(now) >= FLAP_LIMIT ? 10000 : MIN_RESTORE_GAP;
            if (ac_overdraw(&rate)) {
                st = ST_GUARD_BATT;
                if (now - last > 30000) { logmsg("Kilit var (%.0f W) ama adaptor takiliyken pil bosaliyor (%ld mW): dokunulmadi", lim, rate); last = now; }
            } else if (t >= TEMP_GUARD_C) {
                st = ST_GUARD_TEMP;
                if (now - last > 30000) { logmsg("Kilit var (%.0f W) ama GPU %d C: termal koruma, dokunulmadi", lim, t); last = now; }
            } else {
                st = ST_CAPPED;
                if (now - last >= gap) {
                    if (do_restore(wait == WAIT_OBJECT_0 + 1 ? "Uyanis/guc olayi sonrasi kilit kaldirildi" : "Kilit kaldirildi"))
                        st = ST_OK;
                    last = now;
                    g_cur_limit = read_limit();
                }
            }
        }
        g_state = st;
        PostMessageW(g_wnd, WM_STATUS, 0, 0);
    }
    return 0;
}

/* ================================================================ install */
static int is_installed_copy(void) {
    wchar_t self[MAX_PATH]; GetModuleFileNameW(NULL, self, MAX_PATH);
    return _wcsicmp(self, g_exe) == 0;
}

static int install(void) {
    CreateDirectoryW(g_dir, NULL);
    wchar_t self[MAX_PATH]; GetModuleFileNameW(NULL, self, MAX_PATH);
    if (_wcsicmp(self, g_exe) && !CopyFileW(self, g_exe, FALSE)) return 0;
    HKEY k; wchar_t cmd[MAX_PATH + 16];
    swprintf(cmd, MAX_PATH + 16, L"\"%s\" --watch", g_exe);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k)) return 0;
    RegSetValueExW(k, APP_NAME, 0, REG_SZ, (BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return 1;
}

static void uninstall(void) {
    HKEY k;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k)) { RegDeleteValueW(k, APP_NAME); RegCloseKey(k); }
    wchar_t cmd[MAX_PATH * 2];
    swprintf(cmd, MAX_PATH * 2, L"cmd.exe /c timeout /t 2 /nobreak >nul & rmdir /s /q \"%s\"", g_dir);
    STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi;
    si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
}

static void launch_watcher(int show) {
    STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi;
    wchar_t cmd[MAX_PATH + 32];
    swprintf(cmd, MAX_PATH + 32, L"\"%s\" --watch%s", g_exe, show ? L" --show" : L"");
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, g_dir, &si, &pi)) {
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
}

/* ================================================================ GDI+ (flat API) */
typedef float REAL;
typedef struct { REAL X, Y, Width, Height; } GpRectF;
typedef struct { REAL X, Y; } GpPointF;
typedef void GpGraphics, GpPen, GpBrush, GpFont, GpFontFamily, GpStringFormat;
typedef struct { UINT32 GdiplusVersion; void *DebugEventCallback; BOOL SuppressBackgroundThread; BOOL SuppressExternalCodecs; } GdiplusStartupInput;
#define GP __stdcall
int GP GdiplusStartup(ULONG_PTR *, const GdiplusStartupInput *, void *);
int GP GdipCreateFromHDC(HDC, GpGraphics **);
int GP GdipDeleteGraphics(GpGraphics *);
int GP GdipSetSmoothingMode(GpGraphics *, int);
int GP GdipSetTextRenderingHint(GpGraphics *, int);
int GP GdipGraphicsClear(GpGraphics *, DWORD);
int GP GdipCreatePen1(DWORD, REAL, int, GpPen **);
int GP GdipCreatePen2(GpBrush *, REAL, int, GpPen **);
int GP GdipSetPenStartCap(GpPen *, int);
int GP GdipSetPenEndCap(GpPen *, int);
int GP GdipDeletePen(GpPen *);
int GP GdipDrawArc(GpGraphics *, GpPen *, REAL, REAL, REAL, REAL, REAL, REAL);
int GP GdipDrawLine(GpGraphics *, GpPen *, REAL, REAL, REAL, REAL);
int GP GdipCreateSolidFill(DWORD, GpBrush **);
int GP GdipCreateLineBrush(const GpPointF *, const GpPointF *, DWORD, DWORD, int, GpBrush **);
int GP GdipDeleteBrush(GpBrush *);
int GP GdipFillEllipse(GpGraphics *, GpBrush *, REAL, REAL, REAL, REAL);
int GP GdipCreateFontFamilyFromName(const WCHAR *, void *, GpFontFamily **);
int GP GdipDeleteFontFamily(GpFontFamily *);
int GP GdipCreateFont(const GpFontFamily *, REAL, int, int, GpFont **);
int GP GdipDeleteFont(GpFont *);
int GP GdipCreateStringFormat(int, LANGID, GpStringFormat **);
int GP GdipSetStringFormatAlign(GpStringFormat *, int);
int GP GdipSetStringFormatLineAlign(GpStringFormat *, int);
int GP GdipDeleteStringFormat(GpStringFormat *);
int GP GdipDrawString(GpGraphics *, const WCHAR *, INT, const GpFont *, const GpRectF *, const GpStringFormat *, const GpBrush *);
int GP GdipMeasureString(GpGraphics *, const WCHAR *, INT, const GpFont *, const GpRectF *, const GpStringFormat *, GpRectF *, INT *, INT *);

#define UNIT_PX 2
#define CAP_ROUND 2

/* ================================================================ panel UI */
#define UI_W 248
#define UI_H 236
static double g_anim_val;     /* animated gauge value (W) */
static int g_alpha;           /* fade-in */
static float g_s = 1.0f;      /* DPI scale */
static DWORD g_hidden_at;
static RECT g_close_rc;
static int g_close_hot;

static GpFont *mkfont(GpFontFamily *fam, REAL px, int bold) {
    GpFont *f = NULL; GdipCreateFont(fam, px * g_s, bold, UNIT_PX, &f); return f;
}

static void text(GpGraphics *g, const wchar_t *s, GpFont *f, DWORD color, REAL x, REAL y, REAL w, REAL h, int align) {
    GpBrush *b; GdipCreateSolidFill(color, &b);
    GpStringFormat *fmt; GdipCreateStringFormat(0, 0, &fmt);
    GdipSetStringFormatAlign(fmt, align); GdipSetStringFormatLineAlign(fmt, 1);
    GpRectF rc = {x * g_s, y * g_s, w * g_s, h * g_s};
    GdipDrawString(g, s, -1, f, &rc, fmt, b);
    GdipDeleteStringFormat(fmt); GdipDeleteBrush(b);
}

static void ui_paint(HDC hdc, int W, int H) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldbmp = SelectObject(mem, bmp);

    GpGraphics *g; GdipCreateFromHDC(mem, &g);
    GdipSetSmoothingMode(g, 4);
    GdipSetTextRenderingHint(g, 4);
    GdipGraphicsClear(g, 0xFF111318);

    GpFontFamily *fam = NULL;
    if (GdipCreateFontFamilyFromName(L"Segoe UI Variable Display", NULL, &fam)) GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &fam);

    int st = g_state;
    DWORD c1, c2, dot; const wchar_t *label;
    switch (st) {
    case ST_OK:         c1 = 0xFF34E3A0; c2 = 0xFF38BDF8; dot = 0xFF34E3A0; label = L"Korunuyor"; break;
    case ST_GUARD_TEMP: c1 = 0xFFFBBF24; c2 = 0xFFF97316; dot = 0xFFFBBF24; label = L"Sıcak, bekliyor"; break;
    case ST_GUARD_BATT: c1 = 0xFFFBBF24; c2 = 0xFFF97316; dot = 0xFFFBBF24; label = L"Adaptör sınırda"; break;
    case ST_CAPPED:     c1 = 0xFFF87171; c2 = 0xFFEF4444; dot = 0xFFF87171; label = L"Kilit aktif"; break;
    default:            c1 = 0xFF6B7280; c2 = 0xFF6B7280; dot = 0xFF6B7280; label = L"GPU bulunamadı"; break;
    }

    /* header */
    GpFont *fSmall = mkfont(fam, 12, 0);
    text(g, L"DNFix", fSmall, 0xFF6B7385, 16, 10, 100, 20, 0);
    GpPen *xp; GdipCreatePen1(g_close_hot ? 0xFFE5E7EB : 0xFF5B6273, 1.6f * g_s, UNIT_PX, &xp);
    REAL cx0 = (UI_W - 26) * g_s, cy0 = 14 * g_s, cs = 8 * g_s;
    GdipDrawLine(g, xp, cx0, cy0, cx0 + cs, cy0 + cs);
    GdipDrawLine(g, xp, cx0 + cs, cy0, cx0, cy0 + cs);
    GdipDeletePen(xp);
    g_close_rc.left = (LONG)((UI_W - 36) * g_s); g_close_rc.top = 0;
    g_close_rc.right = (LONG)(UI_W * g_s); g_close_rc.bottom = (LONG)(36 * g_s);

    /* gauge */
    REAL R = 74, th = 10, gx = UI_W / 2.0f, gy = 112;
    REAL ax = (gx - R) * g_s, ay = (gy - R) * g_s, aw = 2 * R * g_s;
    double maxv = g_max_seen > 0 ? g_max_seen : 140;
    double frac = g_anim_val / maxv; if (frac < 0) frac = 0; if (frac > 1) frac = 1;
    REAL sweep = (REAL)(270.0 * frac); if (sweep < 1) sweep = 1;

    GpPen *track; GdipCreatePen1(0xFF22262F, th * g_s, UNIT_PX, &track);
    GdipSetPenStartCap(track, CAP_ROUND); GdipSetPenEndCap(track, CAP_ROUND);
    GdipDrawArc(g, track, ax, ay, aw, aw, 135, 270);
    GdipDeletePen(track);

    GpPointF p1 = {ax, ay + aw}, p2 = {ax + aw, ay};
    GpBrush *glowb; GdipCreateLineBrush(&p1, &p2, (c1 & 0x00FFFFFF) | 0x26000000, (c2 & 0x00FFFFFF) | 0x26000000, 0, &glowb);
    GpPen *glow; GdipCreatePen2(glowb, (th + 12) * g_s, UNIT_PX, &glow);
    GdipSetPenStartCap(glow, CAP_ROUND); GdipSetPenEndCap(glow, CAP_ROUND);
    GdipDrawArc(g, glow, ax, ay, aw, aw, 135, sweep);
    GdipDeletePen(glow); GdipDeleteBrush(glowb);

    GpBrush *lb; GdipCreateLineBrush(&p1, &p2, c1, c2, 0, &lb);
    GpPen *val; GdipCreatePen2(lb, th * g_s, UNIT_PX, &val);
    GdipSetPenStartCap(val, CAP_ROUND); GdipSetPenEndCap(val, CAP_ROUND);
    GdipDrawArc(g, val, ax, ay, aw, aw, 135, sweep);
    GdipDeletePen(val); GdipDeleteBrush(lb);

    /* center number */
    wchar_t num[16];
    if (st == ST_NOGPU) wcscpy(num, L"—"); else swprintf(num, 16, L"%.0f", g_anim_val);
    GpFont *fBig = mkfont(fam, 46, 1);
    GpFont *fUnit = mkfont(fam, 13, 0);
    text(g, num, fBig, 0xFFF3F4F6, gx - 70, gy - 34, 140, 56, 1);
    text(g, L"W", fUnit, 0xFF8A93A3, gx - 40, gy + 18, 80, 18, 1);

    /* footer: status */
    GpFont *fStat = mkfont(fam, 13, 0);
    GpStringFormat *fmt; GdipCreateStringFormat(0, 0, &fmt);
    GpRectF lay = {0, 0, 1000, 100}, bb;
    GdipMeasureString(g, label, -1, fStat, &lay, fmt, &bb, NULL, NULL);
    GdipDeleteStringFormat(fmt);
    REAL dotd = 7 * g_s, gap = 7 * g_s;
    REAL total = dotd + gap + bb.Width;
    REAL sx = (UI_W * g_s - total) / 2, sy = 190 * g_s;
    GpBrush *db; GdipCreateSolidFill(dot, &db);
    GdipFillEllipse(g, db, sx, sy + 10 * g_s - dotd / 2, dotd, dotd);
    GdipDeleteBrush(db);
    GpRectF lr = {sx + dotd + gap, sy, bb.Width + 4, 20 * g_s};
    GpBrush *tb; GdipCreateSolidFill(0xFFE5E7EB, &tb);
    GpStringFormat *f2; GdipCreateStringFormat(0, 0, &f2); GdipSetStringFormatLineAlign(f2, 1);
    GdipDrawString(g, label, -1, fStat, &lr, f2, tb);
    GdipDeleteStringFormat(f2); GdipDeleteBrush(tb);

    wchar_t sub[64];
    if (st == ST_NOGPU) sub[0] = 0;
    else swprintf(sub, 64, L"%d°C   ·   %ld düzeltme", g_cur_temp, g_restores);
    text(g, sub, fSmall, 0xFF6B7385, 0, 210, UI_W, 18, 1);

    GdipDeleteFont(fSmall); GdipDeleteFont(fBig); GdipDeleteFont(fUnit); GdipDeleteFont(fStat);
    GdipDeleteFontFamily(fam);
    GdipDeleteGraphics(g);

    BitBlt(hdc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldbmp); DeleteObject(bmp); DeleteDC(mem);
}

static void ui_place(void) {
    UINT dpi = 96;
    HMODULE u = GetModuleHandleW(L"user32.dll");
    UINT (WINAPI *pGetDpiForWindow)(HWND) = (UINT (WINAPI *)(HWND))GetProcAddress(u, "GetDpiForWindow");
    if (pGetDpiForWindow) dpi = pGetDpiForWindow(g_ui);
    g_s = dpi / 96.0f;
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = (int)(UI_W * g_s), h = (int)(UI_H * g_s), m = (int)(12 * g_s);
    SetWindowPos(g_ui, HWND_TOPMOST, wa.right - w - m, wa.bottom - h - m, w, h, SWP_NOACTIVATE);
}

static void ui_show(void) {
    if (!g_ui) return;
    if (IsWindowVisible(g_ui)) { SetForegroundWindow(g_ui); return; }
    ui_place();
    g_anim_val = 0; g_alpha = 0;
    SetLayeredWindowAttributes(g_ui, 0, 0, LWA_ALPHA);
    ShowWindow(g_ui, SW_SHOW);
    SetForegroundWindow(g_ui);
    SetTimer(g_ui, 1, 16, NULL);
}

static void ui_hide(void) {
    if (g_ui && IsWindowVisible(g_ui)) { ShowWindow(g_ui, SW_HIDE); KillTimer(g_ui, 1); g_hidden_at = GetTickCount(); }
}

static LRESULT CALLBACK uiproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_TIMER: {
        int dirty = 0;
        if (g_alpha < 255) { g_alpha += 32; if (g_alpha > 255) g_alpha = 255; SetLayeredWindowAttributes(h, 0, (BYTE)g_alpha, LWA_ALPHA); }
        double target = g_cur_limit;
        if (fabs(target - g_anim_val) > 0.3) { g_anim_val += (target - g_anim_val) * 0.12; dirty = 1; }
        else if (g_anim_val != target) { g_anim_val = target; dirty = 1; }
        if (dirty) InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        ui_paint(dc, rc.right, rc.bottom);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)}; ScreenToClient(h, &p);
        if (PtInRect(&g_close_rc, p)) return HTCLIENT;
        return HTCAPTION;
    }
    case WM_MOUSEMOVE: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        int hot = PtInRect(&g_close_rc, p);
        if (hot != g_close_hot) { g_close_hot = hot; InvalidateRect(h, NULL, FALSE); }
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: if (g_close_hot) { g_close_hot = 0; InvalidateRect(h, NULL, FALSE); } return 0;
    case WM_LBUTTONUP: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        if (PtInRect(&g_close_rc, p)) ui_hide();
        return 0;
    }
    case WM_NCRBUTTONUP: case WM_RBUTTONUP:
        PostMessageW(g_wnd, WM_TRAY, 0, WM_RBUTTONUP); return 0;
    case WM_KEYDOWN: if (w == VK_ESCAPE) ui_hide(); return 0;
    case WM_ACTIVATE: if (LOWORD(w) == WA_INACTIVE) ui_hide(); return 0;
    case WM_DPICHANGED: ui_place(); InvalidateRect(h, NULL, FALSE); return 0;
    case WM_CLOSE: ui_hide(); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void ui_create(HINSTANCE hi) {
    WNDCLASSW wc = {0};
    wc.style = CS_DROPSHADOW; wc.lpfnWndProc = uiproc; wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = UI_CLASS;
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    g_ui = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, UI_CLASS, APP_NAME,
                           WS_POPUP, 0, 0, UI_W, UI_H, NULL, NULL, hi, NULL);
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        HRESULT (WINAPI *pSet)(HWND, DWORD, LPCVOID, DWORD) = (HRESULT (WINAPI *)(HWND, DWORD, LPCVOID, DWORD))GetProcAddress(dwm, "DwmSetWindowAttribute");
        if (pSet) {
            int round = 2;  pSet(g_ui, 33, &round, sizeof round);  /* DWMWA_WINDOW_CORNER_PREFERENCE = ROUND */
            int dark = 1;   pSet(g_ui, 20, &dark, sizeof dark);    /* DWMWA_USE_IMMERSIVE_DARK_MODE */
            DWORD border = 0xFF2A2F3A & 0x00FFFFFF; /* COLORREF 0x00BBGGRR */
            border = RGB(0x2A, 0x2F, 0x3A); pSet(g_ui, 34, &border, sizeof border); /* DWMWA_BORDER_COLOR */
        }
    }
}

/* ================================================================ tray */
static NOTIFYICONDATAW g_nid;

static void tray_update(void) {
    if (g_cur_limit > 0)
        swprintf(g_nid.szTip, 128, L"DNFix · %.0f W · %d°C", g_cur_limit, g_cur_temp);
    else
        swprintf(g_nid.szTip, 128, L"DNFix · GPU okunamıyor");
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void tray_menu(HWND h) {
    POINT p; GetCursorPos(&p);
    HMENU mn = CreatePopupMenu();
    AppendMenuW(mn, MF_STRING, ID_SHOW, L"Göster");
    AppendMenuW(mn, MF_STRING, ID_FIX, L"Şimdi düzelt");
    AppendMenuW(mn, MF_STRING, ID_LOG, L"Logu aç");
    AppendMenuW(mn, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mn, MF_STRING, ID_UNINST, L"Kaldır");
    AppendMenuW(mn, MF_STRING, ID_EXIT, L"Çıkış");
    SetMenuDefaultItem(mn, ID_SHOW, FALSE);
    SetForegroundWindow(h);
    TrackPopupMenu(mn, TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
    PostMessageW(h, WM_NULL, 0, 0);
    DestroyMenu(mn);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static UINT taskbar_created;
    if (!taskbar_created) taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    if (m == taskbar_created) { g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; Shell_NotifyIconW(NIM_ADD, &g_nid); return 0; }
    switch (m) {
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND || w == PBT_APMPOWERSTATUSCHANGE) {
            logmsg("Guc olayi (%u) - hemen kontrol", (unsigned)w);
            SetEvent(g_wake);
        }
        return TRUE;
    case WM_STATUS: tray_update(); return 0;
    case WM_SHOWUI: ui_show(); return 0;
    case WM_TRAY:
        switch (LOWORD(l)) {
        case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
            if (GetTickCount() - g_hidden_at > 250) ui_show();
            break;
        case WM_RBUTTONUP: case WM_CONTEXTMENU:
            tray_menu(h); break;
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_SHOW: ui_show(); break;
        case ID_FIX: do_restore("Elle duzeltme"); g_cur_limit = read_limit(); tray_update(); break;
        case ID_LOG: ShellExecuteW(NULL, L"open", g_log, NULL, NULL, SW_SHOW); break;
        case ID_UNINST:
            if (MessageBoxW(NULL, L"DNFix kaldırılsın mı?", APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                logmsg("Kaldiriliyor");
                uninstall(); DestroyWindow(h);
            }
            break;
        case ID_EXIT: DestroyWindow(h); break;
        }
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        SetEvent(g_stop);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static int run_watcher(HINSTANCE hi, int show) {
    HANDLE mtx = CreateMutexW(NULL, TRUE, MUTEX_NAME);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(WND_CLASS, NULL);
        if (other && show) PostMessageW(other, WM_SHOWUI, 0, 0);
        return 0;
    }
    InitializeCriticalSection(&g_fixcs);

    ULONG_PTR tok; GdiplusStartupInput gsi = {1, NULL, FALSE, FALSE};
    GdiplusStartup(&tok, &gsi, NULL);

    logmsg("DNFix %ls basladi", APP_VER);
    if (!nvml_load() || !nvapi_load()) {
        MessageBoxW(NULL, L"NVIDIA sürücüsüne bağlanılamadı.\nAyrıntı: %LOCALAPPDATA%\\DNFix\\dnfix.log", APP_NAME, MB_ICONERROR);
        return 1;
    }
    double def = read_default();
    if (def > 0) { double f = def * 0.75; g_floor = f < 100.0 ? f : 100.0; }
    g_cur_limit = read_limit(); g_cur_temp = read_temp();
    g_max_seen = g_cur_limit > def ? g_cur_limit : def;
    g_state = g_cur_limit > 0 ? (g_cur_limit < g_floor ? ST_CAPPED : ST_OK) : ST_NOGPU;
    logmsg("Varsayilan limit %.0f W, kilit esigi %.0f W, termal koruma %d C, su an %.0f W",
           def, g_floor, TEMP_GUARD_C, g_cur_limit);

    WNDCLASSW wc = {0}; wc.lpfnWndProc = wndproc; wc.hInstance = hi; wc.lpszClassName = WND_CLASS;
    RegisterClassW(&wc);
    g_wnd = CreateWindowW(WND_CLASS, APP_NAME, 0, 0, 0, 0, 0, NULL, NULL, hi, NULL);
    ui_create(hi);

    g_nid.cbSize = sizeof g_nid; g_nid.hWnd = g_wnd; g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_SHIELD);
    wcscpy(g_nid.szTip, L"DNFix");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE th = CreateThread(NULL, 0, watch_thread, NULL, 0, NULL);
    if (show) ui_show();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    WaitForSingleObject(th, 3000);
    logmsg("DNFix durdu");
    ReleaseMutex(mtx);
    return 0;
}

/* ================================================================ entry */
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR args, int show) {
    (void)prev; (void)show;
    InitializeCriticalSection(&g_logcs);
    init_paths();
    CreateDirectoryW(g_dir, NULL);

    if (wcsstr(args, L"--watch")) return run_watcher(hi, wcsstr(args, L"--show") != NULL);

    if (wcsstr(args, L"--uninstall")) {
        HWND other = FindWindowW(WND_CLASS, NULL);
        if (other) { PostMessageW(other, WM_COMMAND, ID_EXIT, 0); Sleep(1500); }
        uninstall(); MessageBoxW(NULL, L"DNFix kaldırıldı.", APP_NAME, MB_ICONINFORMATION); return 0;
    }

    /* Already running -> just open the panel */
    HWND other = FindWindowW(WND_CLASS, NULL);
    if (other) { PostMessageW(other, WM_SHOWUI, 0, 0); return 0; }

    if (!is_installed_copy() &&
        MessageBoxW(NULL,
            L"GPU'nun 25/30/45 W'a kilitlenmesini otomatik düzeltir.\n\n"
            L"Windows ile başlar, yönetici izni gerekmez.\n"
            L"Saatin yanındaki simgeden yönetilir.\n\n"
            L"Kurulsun mu?",
            APP_NAME, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 0;
    if (!install()) {
        MessageBoxW(NULL, L"Kurulum başarısız.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    launch_watcher(1);
    return 0;
}
