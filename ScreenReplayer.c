/*
 * ScreenReplayer
 *
 *   - 托盘常驻, 按设定帧率截屏(JPEG), 环形缓冲保留最近 N 分钟
 *   - 存储介质: 内存环形缓冲 / 硬盘环形缓冲(可跨重启保留)
 *   - 硬盘模式使用追加式索引, 重启后自动接续并插入 3 秒黑场作为分界线
 *   - 应用设置时按物理内存 60% / C 盘剩余 40% 审计预估占用
 *   - 回看: 播放/暂停、拖动、0.25x-8x、导出 MP4(Media Foundation)
 *
 * 编译: 见 build.bat
 */

#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <gdiplus/gdiplus.h>

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif
#ifndef CSIDL_LOCAL_APPDATA
#define CSIDL_LOCAL_APPDATA 0x001C
#endif
#ifndef CSIDL_DESKTOPDIRECTORY
#define CSIDL_DESKTOPDIRECTORY 0x0010
#endif

#define WM_TRAYICON        (WM_APP + 1)
#define WM_CAPTURED_HOTKEY (WM_APP + 2)

#define APP_NAME          L"ScreenReplayer"
#define SETTINGS_TITLE    L"XDHScreenReplayer-setting"
#define PLAYBACK_TITLE    L"ScreenReplayer"

#define IDI_APP           1
#define IDI_TRAY          2
#define IDI_TRAY_GRAY     3

#define ID_TRAYICON       1001
#define ID_TIMER_CAPTURE  2001
#define ID_TIMER_PLAYBACK 2002
#define HOTKEY_ID         3001

#define DEFAULT_MINUTES 5
#define DEFAULT_FPS     5

#define CTRL_BAR_H        48
#define PLAYBACK_TICK_MS  30
#define JPEG_QUALITY      55
#define SESSION_GAP_MS    3000

#define MEMORY_BUDGET ((size_t)900 * 1024 * 1024)
#define DISK_BUDGET   ((size_t)2048 * 1024 * 1024)

#define STORE_MEMORY 0
#define STORE_DISK   1

#define IDC_MINUTES 101
#define IDC_HOTKEY  102
#define IDC_APPLY   103
#define IDC_FPS     106
#define IDC_STORE   107

#define IDC_PLAY    202
#define IDC_SPEED   204
#define IDC_SEEK    205
#define IDC_EXPORT  206
#define IDC_EXIT    207

#define IDC_EXP_BAR    901
#define IDC_EXP_CANCEL 902

/* ---------------------------------------------------------------- 数据 */

typedef struct {
    BYTE* data;      /* 内存模式: JPEG 数据; 硬盘模式恒为 NULL */
    DWORD size;
    DWORD seq;       /* 硬盘模式: 文件名序号 */
    DWORD tick;      /* 时间轴(毫秒, 相对 g_EpochBase) */
    int   width;
    int   height;
} Frame;

#pragma pack(push, 1)
typedef struct {
    DWORD     seq;
    DWORD     size;
    ULONGLONG ms;    /* 墙钟毫秒(epoch) */
    int       w;
    int       h;
} IdxRec;
#pragma pack(pop)

/* ---------------------------------------------------------------- 全局 */

static HINSTANCE g_hInst = NULL;
static HWND  g_hMainWnd = NULL;
static HWND  g_hSettingsWnd = NULL;
static HWND  g_hPlaybackWnd = NULL;
static HFONT g_hFont = NULL;
static UINT  g_TaskbarCreatedMsg = 0;
static HANDLE g_hMutex = NULL;

static HICON g_hIconApp = NULL;
static HICON g_hIconTray = NULL;
static HICON g_hIconTrayGray = NULL;

static int   g_StoreMinutes = DEFAULT_MINUTES;
static int   g_Fps = DEFAULT_FPS;
static int   g_StorageMode = STORE_MEMORY;
static UINT  g_HotkeyMod = MOD_CONTROL | MOD_ALT;
static UINT  g_HotkeyVk = 'R';

static Frame* g_Frames = NULL;
static int    g_Capacity = 0;
static int    g_Head = 0;
static int    g_Count = 0;
static size_t g_TotalBytes = 0;
static size_t g_Budget = MEMORY_BUDGET;
static DWORD  g_SeqNext = 1;

static wchar_t g_CacheDir[MAX_PATH] = L"";
static ULONGLONG g_EpochBase = 0;
static ULONGLONG g_TickOffset = 0;      /* 压缩睡眠/休眠空档用 */
static DWORD     g_LastCapTick = 0;

static ULONG_PTR g_GdiplusToken = 0;

static HHOOK g_hHotkeyHook = NULL;
static BOOL  g_CapturingHotkey = FALSE;
static UINT  g_CaptureMod = 0;
static UINT  g_CaptureVk = 0;

static BOOL  g_IsPlayingBack = FALSE;
static BOOL  g_Paused = FALSE;
static BOOL  g_Playing = FALSE;
static int   g_PlayIndex = 0;
static DWORD g_PlayPosMs = 0;
static float g_Speed = 1.0f;
static int   g_SpeedIndex = 2;
static DWORD g_LastTick = 0;
static BOOL  g_UpdatingSeek = FALSE;

static const float kSpeeds[] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 6.0f, 8.0f };
static const wchar_t* kSpeedText[] = { L"0.25x", L"0.5x", L"1.0x", L"2.0x",
                                       L"4.0x", L"6.0x", L"8.0x" };
#define SPEED_COUNT ((int)(sizeof(kSpeeds) / sizeof(kSpeeds[0])))

static HBITMAP g_CacheBmp = NULL;
static int     g_CacheIndex = -1;
static int     g_CacheW = 0;
static int     g_CacheH = 0;

static HDC     g_PbDC = NULL;
static HBITMAP g_PbBmp = NULL;
static int     g_PbW = 0;
static int     g_PbH = 0;

static HDC     g_CapDC = NULL;
static HBITMAP g_CapBmp = NULL;
static void*   g_CapBits = NULL;
static int     g_CapW = 0;
static int     g_CapH = 0;

static HWND g_hExpWnd = NULL;
static HWND g_hExpBar = NULL;
static int  g_ExpTotal = 0;
static int  g_ExpDone = 0;
static BOOL g_ExpCancel = FALSE;

static const CLSID CLSID_JpegEncoder =
    { 0x557CF401, 0x1A04, 0x11D3, { 0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E } };
static const GUID GUID_EncoderQuality =
    { 0x1D5BE4B5, 0xFA4A, 0x452D, { 0x9C, 0xDD, 0x5D, 0xB3, 0x51, 0x05, 0xE7, 0xEB } };

/* ---------------------------------------------------------------- 声明 */

static LRESULT CALLBACK MainWndProc(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK SettingsWndProc(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK PlaybackWndProc(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK ExportWndProc(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK HotkeyCaptureProc(int, WPARAM, LPARAM);

static void InitTrayIcon(HWND);
static void RemoveTrayIcon(HWND);
static void UpdateTrayIcon(void);
static void ShowSettings(void);
static void ShowTrayMenu(HWND);
static void SetPaused(BOOL);
static void CaptureFrame(void);
static void RebuildBuffer(void);
static void FreeFrameArray(void);
static void PushFrame(BYTE* data, DWORD size, int w, int h, DWORD tick);
static void DropOldestFrame(void);
static Frame* GetFrameAt(int i);
static BYTE* GetFrameBytes(const Frame* f, DWORD* outSize);
static void LoadFramesFromDisk(void);
static void InsertSessionGap(void);
static void StartPlayback(void);
static void StopPlayback(void);
static void RestartCaptureTimer(void);
static void SaveSettings(void);
static void LoadSettings(void);
static void ApplyHotkey(void);
static void UpdateHotkeyButton(HWND);
static void FormatHotkey(UINT mod, UINT vk, wchar_t* out, int cch);
static BOOL EncodeJpegFromBits(const void* bits, int w, int h, int stride,
                               int quality, BYTE** out, DWORD* outSize);
static HBITMAP DecodeJpegToHBITMAP(const BYTE* data, DWORD size);
static void ClearCache(void);
static BOOL EnsureCaptureSurface(int w, int h);
static void ReleaseCaptureSurface(void);
static void ReleasePlaybackBuffer(void);

/* ---------------------------------------------------------------- 工具 */

static ULONGLONG NowMs(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (u.QuadPart - 116444736000000000ULL) / 10000ULL;
}

/* 帧时间轴: 起点设在 1e9ms 处, 保证重启后仍可与历史帧拼接;
   过程中遇到睡眠/休眠造成的长空档, 由 g_TickOffset 把空档压到 3 秒内 */
static DWORD TickNow(void)
{
    return (DWORD)(NowMs() - g_EpochBase - g_TickOffset);
}

static void FormatBytes(ULONGLONG bytes, wchar_t* out, int cch)
{
    if (bytes >= (ULONGLONG)1024 * 1024 * 1024)
        _snwprintf(out, cch, L"%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024 * 1024)
        _snwprintf(out, cch, L"%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else
        _snwprintf(out, cch, L"%llu KB", (unsigned long long)(bytes / 1024));
    out[cch - 1] = 0;
}

static UINT GetCaptureIntervalMs(void)
{
    UINT ms = 1000 / (g_Fps > 0 ? g_Fps : DEFAULT_FPS);
    if (ms < 40) ms = 40;
    return ms;
}

static int GetTargetCapacity(void)
{
    LONGLONG cap = (LONGLONG)g_StoreMinutes * 60 * (g_Fps > 0 ? g_Fps : DEFAULT_FPS);
    if (cap < 10) cap = 10;
    if (cap > 2000000) cap = 2000000;
    return (int)cap;
}

static void GetIniPath(wchar_t* out, int cch)
{
    out[0] = 0;
    if (!GetModuleFileNameW(NULL, out, cch)) return;
    {
        wchar_t* p = wcsrchr(out, L'\\');
        if (p) lstrcpynW(p + 1, L"ScreenReplayer.ini", cch - (int)(p + 1 - out));
    }
}

static void SaveSettings(void)
{
    wchar_t path[MAX_PATH], val[32];
    GetIniPath(path, MAX_PATH);
    wsprintfW(val, L"%d", g_StoreMinutes);
    WritePrivateProfileStringW(L"Settings", L"Minutes", val, path);
    wsprintfW(val, L"%d", g_Fps);
    WritePrivateProfileStringW(L"Settings", L"Fps", val, path);
    wsprintfW(val, L"%d", g_StorageMode);
    WritePrivateProfileStringW(L"Settings", L"Storage", val, path);
    wsprintfW(val, L"%u", g_HotkeyMod);
    WritePrivateProfileStringW(L"Settings", L"HotkeyMod", val, path);
    wsprintfW(val, L"%u", g_HotkeyVk);
    WritePrivateProfileStringW(L"Settings", L"HotkeyVk", val, path);
}

static void LoadSettings(void)
{
    wchar_t path[MAX_PATH];
    int v;
    UINT mod, vk;

    GetIniPath(path, MAX_PATH);

    v = (int)GetPrivateProfileIntW(L"Settings", L"Minutes", DEFAULT_MINUTES, path);
    if (v < 1) v = 1;
    g_StoreMinutes = v;

    v = (int)GetPrivateProfileIntW(L"Settings", L"Fps", DEFAULT_FPS, path);
    if (v < 1) v = 1;
    if (v > 10) v = 10;
    g_Fps = v;

    v = (int)GetPrivateProfileIntW(L"Settings", L"Storage", STORE_MEMORY, path);
    g_StorageMode = (v == STORE_DISK) ? STORE_DISK : STORE_MEMORY;

    mod = (UINT)GetPrivateProfileIntW(L"Settings", L"HotkeyMod",
                                      (int)(MOD_CONTROL | MOD_ALT), path);
    mod &= (MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_WIN);
    vk = (UINT)GetPrivateProfileIntW(L"Settings", L"HotkeyVk", 'R', path);
    if (vk == 0 || vk > 0xFF) vk = 'R';
    g_HotkeyMod = mod;
    g_HotkeyVk = vk;
}

/* ---------------------------------------------------------------- 硬盘缓存 */

static void BuildCacheDir(void)
{
    wchar_t base[MAX_PATH];

    base[0] = 0;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base)) || !base[0]) {
        if (!GetTempPathW(MAX_PATH, base)) lstrcpynW(base, L".", MAX_PATH);
    }
    wsprintfW(g_CacheDir, L"%s\\ScreenReplayer\\cache", base);
}

static void EnsureCacheDir(void)
{
    wchar_t parent[MAX_PATH];
    int i, len;

    if (!g_CacheDir[0]) BuildCacheDir();

    lstrcpynW(parent, g_CacheDir, MAX_PATH);
    len = lstrlenW(parent);
    for (i = len - 1; i > 2; i--) {
        if (parent[i] == L'\\') {
            parent[i] = 0;
            CreateDirectoryW(parent, NULL);
            parent[i] = L'\\';
            break;
        }
    }
    CreateDirectoryW(g_CacheDir, NULL);
}

static void ClearDiskHistory(void)
{
    wchar_t mask[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    if (!g_CacheDir[0]) return;
    wsprintfW(mask, L"%s\\*.jpg", g_CacheDir);
    h = FindFirstFileW(mask, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t full[MAX_PATH];
            wsprintfW(full, L"%s\\%s", g_CacheDir, fd.cFileName);
            DeleteFileW(full);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    wsprintfW(mask, L"%s\\index.dat", g_CacheDir);
    DeleteFileW(mask);
}

static void FramePath(DWORD seq, wchar_t* out, int cch)
{
    _snwprintf(out, cch, L"%s\\%08u.jpg", g_CacheDir, seq);
    out[cch - 1] = 0;
}

static void IndexPath(wchar_t* out, int cch)
{
    _snwprintf(out, cch, L"%s\\index.dat", g_CacheDir);
    out[cch - 1] = 0;
}

static BOOL WriteFrameFile(DWORD seq, const BYTE* data, DWORD size)
{
    wchar_t path[MAX_PATH];
    FILE* fp;
    size_t n;

    EnsureCacheDir();
    FramePath(seq, path, MAX_PATH);
    fp = _wfopen(path, L"wb");
    if (!fp) return FALSE;
    n = fwrite(data, 1, size, fp);
    fclose(fp);
    if (n != size) { DeleteFileW(path); return FALSE; }
    return TRUE;
}

static BYTE* ReadFrameFile(DWORD seq, DWORD* outSize)
{
    wchar_t path[MAX_PATH];
    FILE* fp;
    long len;
    BYTE* buf;

    *outSize = 0;
    FramePath(seq, path, MAX_PATH);
    fp = _wfopen(path, L"rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    len = ftell(fp);
    if (len <= 0) { fclose(fp); return NULL; }
    rewind(fp);
    buf = (BYTE*)malloc((size_t)len);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)len, fp) != (size_t)len) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *outSize = (DWORD)len;
    return buf;
}

/* 时间轴发生跳变(压缩空档)后, 追加式索引里旧记录的时间映射就过期了,
   需要整份重写, 否则回放时间轴上仍会留下那段空洞 */
static void RewriteIndex(void)
{
    wchar_t path[MAX_PATH];
    FILE* fp;
    DWORD nowTick;
    ULONGLONG nowMs;
    int i;

    if (g_StorageMode != STORE_DISK || !g_CacheDir[0]) return;
    IndexPath(path, MAX_PATH);
    fp = _wfopen(path, L"wb");
    if (!fp) return;

    nowTick = TickNow();
    nowMs = NowMs();
    for (i = 0; i < g_Count; i++) {
        Frame* f = GetFrameAt(i);
        IdxRec r;
        ULONGLONG back;
        if (!f) continue;
        back = (nowTick > f->tick) ? (ULONGLONG)(nowTick - f->tick) : 0;
        r.seq = f->seq;
        r.size = f->size;
        r.ms = (nowMs > back) ? (nowMs - back) : 0;
        r.w = f->width;
        r.h = f->height;
        fwrite(&r, sizeof(r), 1, fp);
    }
    fclose(fp);
}

static void AppendIndex(const Frame* f)
{
    wchar_t path[MAX_PATH];
    IdxRec rec;
    FILE* fp;

    if (g_StorageMode != STORE_DISK) return;
    IndexPath(path, MAX_PATH);
    fp = _wfopen(path, L"ab");
    if (!fp) return;
    rec.seq = f->seq;
    rec.size = f->size;
    /* 存"时间轴时间"而不是裸墙钟: 这样索引里记录的就是压缩后的连续时间,
       下次启动读取时不会把睡眠/关机的空档重新摊回回放时间轴 */
    {
        DWORD nowTick = TickNow();
        ULONGLONG nowMs = NowMs();
        ULONGLONG back = (nowTick > f->tick) ? (ULONGLONG)(nowTick - f->tick) : 0;
        rec.ms = (nowMs > back) ? (nowMs - back) : 0;
    }
    rec.w = f->width;
    rec.h = f->height;
    fwrite(&rec, sizeof(rec), 1, fp);
    fclose(fp);
}

/* ---------------------------------------------------------------- 帧缓冲 */

static Frame* GetFrameAt(int i)
{
    int idx;
    if (!g_Frames || g_Capacity <= 0 || i < 0 || i >= g_Count) return NULL;
    idx = (g_Head - g_Count + i) % g_Capacity;
    if (idx < 0) idx += g_Capacity;
    return &g_Frames[idx];
}

static BYTE* GetFrameBytes(const Frame* f, DWORD* outSize)
{
    BYTE* p;

    *outSize = 0;
    if (!f || f->size == 0) return NULL;

    if (g_StorageMode == STORE_DISK)
        return ReadFrameFile(f->seq, outSize);

    if (!f->data) return NULL;
    p = (BYTE*)malloc(f->size);
    if (!p) return NULL;
    memcpy(p, f->data, f->size);
    *outSize = f->size;
    return p;
}

static void DropOldestFrame(void)
{
    int idx;
    Frame* f;

    if (g_Count <= 0) return;
    idx = (g_Head - g_Count) % g_Capacity;
    if (idx < 0) idx += g_Capacity;
    f = &g_Frames[idx];

    if (g_StorageMode == STORE_DISK) {
        wchar_t path[MAX_PATH];
        FramePath(f->seq, path, MAX_PATH);
        DeleteFileW(path);
    } else if (f->data) {
        free(f->data);
    }
    f->data = NULL;
    g_TotalBytes -= f->size;
    f->size = 0;
    g_Count--;
}

static void PushFrame(BYTE* data, DWORD size, int w, int h, DWORD tick)
{
    Frame* f;

    if (!g_Frames || g_Capacity <= 0) { free(data); return; }
    if (size > g_Budget) { free(data); return; }

    while (g_Count > 0 && (g_Count >= g_Capacity || g_TotalBytes + size > g_Budget))
        DropOldestFrame();

    f = &g_Frames[g_Head];
    if (f->data) {
        g_TotalBytes -= f->size;
        free(f->data);
        f->data = NULL;
        f->size = 0;
    }
    f->data = NULL;

    if (g_StorageMode == STORE_DISK) {
        f->seq = g_SeqNext++;
        if (!WriteFrameFile(f->seq, data, size)) {
            free(data);
            return;
        }
        free(data);
    } else {
        f->data = data;
    }

    f->size = size;
    f->tick = tick;
    f->width = w;
    f->height = h;
    g_TotalBytes += size;

    if (g_StorageMode == STORE_DISK) AppendIndex(f);

    g_Head = (g_Head + 1) % g_Capacity;
    if (g_Count < g_Capacity) g_Count++;
}

static void FreeFrameArray(void)
{
    if (g_Frames) {
        int i;
        for (i = 0; i < g_Capacity; i++)
            if (g_Frames[i].data) free(g_Frames[i].data);
        free(g_Frames);
        g_Frames = NULL;
    }
    g_Capacity = 0;
    g_Head = 0;
    g_Count = 0;
    g_TotalBytes = 0;
}

/* 读取 index.dat, 交接到当前会话的时间轴上(最新一帧落在 TickNow()-3s) */
static void LoadFramesFromDisk(void)
{
    wchar_t path[MAX_PATH];
    FILE* fp;
    IdxRec rec;
    IdxRec* recs = NULL;
    int nrec = 0, cap = 0, i, start;
    ULONGLONG newestMs;
    DWORD nowTick;

    if (!g_CacheDir[0] || !g_Frames || g_Capacity <= 0) return;
    IndexPath(path, MAX_PATH);
    fp = _wfopen(path, L"rb");
    if (!fp) return;

    while (fread(&rec, sizeof(rec), 1, fp) == 1) {
        wchar_t jp[MAX_PATH];
        if (rec.size == 0 || rec.seq == 0) continue;
        FramePath(rec.seq, jp, MAX_PATH);
        if (GetFileAttributesW(jp) == INVALID_FILE_ATTRIBUTES) continue;
        if (nrec == cap) {
            int nc = cap ? cap * 2 : 512;
            IdxRec* np = (IdxRec*)realloc(recs, (size_t)nc * sizeof(IdxRec));
            if (!np) break;
            recs = np;
            cap = nc;
        }
        recs[nrec++] = rec;
    }
    fclose(fp);

    if (nrec == 0) { free(recs); return; }

    start = 0;
    if (nrec > g_Capacity) start = nrec - g_Capacity;

    newestMs = recs[nrec - 1].ms;
    nowTick = TickNow();

    for (i = start; i < nrec; i++) {
        Frame* f = &g_Frames[g_Head];
        ULONGLONG back = (newestMs > recs[i].ms) ? (newestMs - recs[i].ms) : 0;

        /* 关键: 旧会话整体平移, 只保留帧间真实间隔, 不把"关机时长"算进时间轴。
           最新一帧落在 nowTick-SESSION_GAP_MS, 中间由黑场帧补足, 否则播放时
           会在最后一屏上僵住整个关机时长。 */
        back += SESSION_GAP_MS;
        if (back > (ULONGLONG)nowTick - 1000) back = (ULONGLONG)nowTick - 1000;

        f->data = NULL;
        f->seq = recs[i].seq;
        f->size = recs[i].size;
        f->width = recs[i].w;
        f->height = recs[i].h;
        f->tick = nowTick - (DWORD)back;

        g_TotalBytes += f->size;
        g_Head = (g_Head + 1) % g_Capacity;
        g_Count++;
    }

    /* 序号接续, 避免覆盖历史文件名 */
    {
        DWORD maxSeq = 0;
        for (i = 0; i < g_Count; i++) {
            Frame* f = GetFrameAt(i);
            if (f && f->seq > maxSeq) maxSeq = f->seq;
        }
        if (g_SeqNext <= maxSeq) g_SeqNext = maxSeq + 1;
    }

    /* 索引压缩重写: 按"压缩后的时间轴"回写墙钟时间。
       这一步很关键 —— 若原样保留旧记录, 关机造成的时间空洞会一直留在索引里,
       每次重启都会重新摊开成长长的僵持。 */
    {
        FILE* of = _wfopen(path, L"wb");
        ULONGLONG nowMs = NowMs();
        if (of) {
            for (i = 0; i < g_Count; i++) {
                Frame* f = GetFrameAt(i);
                ULONGLONG back;
                IdxRec r2;
                if (!f) continue;
                back = (ULONGLONG)(nowTick - f->tick);
                r2.seq = f->seq;
                r2.size = f->size;
                r2.ms = (nowMs > back) ? (nowMs - back) : 0;
                r2.w = f->width;
                r2.h = f->height;
                fwrite(&r2, sizeof(r2), 1, of);
            }
            fclose(of);
        }
    }
    free(recs);
}

/* 上一次运行与新会话之间插入 3 秒黑场 */
static void InsertSessionGap(void)
{
    int w, h, i;
    BITMAPINFO bi;
    HDC dc;
    HBITMAP bmp, old;
    void* bits = NULL;
    BYTE* jpg = NULL;
    DWORD size = 0;
    DWORD nowTick;

    if (g_Count <= 0) return;

    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return;

    dc = CreateCompatibleDC(NULL);
    if (!dc) return;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { DeleteDC(dc); return; }
    old = (HBITMAP)SelectObject(dc, bmp);
    ZeroMemory(bits, (size_t)w * h * 4);

    /* 必须在释放 DIB 之前完成编码, 否则 bits 已失效 */
    if (!EncodeJpegFromBits(bits, w, h, w * 4, 40, &jpg, &size)) {
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
        return;
    }
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);

    nowTick = TickNow();
    for (i = 0; i < 3; i++) {
        BYTE* copy = (BYTE*)malloc(size);
        if (!copy) break;
        memcpy(copy, jpg, size);
        /* 旧会话末帧在 nowTick-3000, 黑场依次占据 -2000 / -1000 / 当前 */
        PushFrame(copy, size, w, h,
                  nowTick - (DWORD)(SESSION_GAP_MS - (i + 1) * 1000));
    }
    free(jpg);
}

static void RebuildBuffer(void)
{
    FreeFrameArray();
    g_LastCapTick = 0;

    if (g_StorageMode == STORE_MEMORY) ClearDiskHistory();

    g_Budget = (g_StorageMode == STORE_DISK) ? DISK_BUDGET : MEMORY_BUDGET;
    g_Capacity = GetTargetCapacity();
    g_Frames = (Frame*)calloc((size_t)g_Capacity, sizeof(Frame));
    if (!g_Frames) { g_Capacity = 0; return; }

    if (g_StorageMode == STORE_DISK) {
        EnsureCacheDir();
        LoadFramesFromDisk();
    }
}

/* ---------------------------------------------------------------- JPEG */

static BOOL EncodeJpegFromBits(const void* bits, int w, int h, int stride,
                               int quality, BYTE** out, DWORD* outSize)
{
    GpBitmap* bmp = NULL;
    IStream*  st = NULL;
    EncoderParameters ep;
    ULONG q = (ULONG)quality;
    BOOL ok = FALSE;
    STATSTG stat;
    HGLOBAL hg = NULL;

    *out = NULL;
    *outSize = 0;

    if (GdipCreateBitmapFromScan0(w, h, stride, PixelFormat32bppRGB,
                                  (BYTE*)bits, &bmp) != Ok || !bmp)
        return FALSE;

    if (FAILED(CreateStreamOnHGlobal(NULL, TRUE, &st))) {
        GdipDisposeImage((GpImage*)bmp);
        return FALSE;
    }

    ZeroMemory(&ep, sizeof(ep));
    ep.Count = 1;
    ep.Parameter[0].Guid = GUID_EncoderQuality;
    ep.Parameter[0].NumberOfValues = 1;
    ep.Parameter[0].Type = EncoderParameterValueTypeLong;
    ep.Parameter[0].Value = &q;

    if (GdipSaveImageToStream((GpImage*)bmp, st, &CLSID_JpegEncoder, &ep) == Ok &&
        st->lpVtbl->Stat(st, &stat, STATFLAG_NONAME) == S_OK &&
        stat.cbSize.QuadPart > 0) {
        if (GetHGlobalFromStream(st, &hg) == S_OK) {
            void* p = GlobalLock(hg);
            if (p) {
                *out = (BYTE*)malloc((size_t)stat.cbSize.QuadPart);
                if (*out) {
                    memcpy(*out, p, (size_t)stat.cbSize.QuadPart);
                    *outSize = (DWORD)stat.cbSize.QuadPart;
                    ok = TRUE;
                }
                GlobalUnlock(hg);
            }
        }
    }

    st->lpVtbl->Release(st);
    GdipDisposeImage((GpImage*)bmp);
    return ok;
}

static HBITMAP DecodeJpegToHBITMAP(const BYTE* data, DWORD size)
{
    HGLOBAL  hg = NULL;
    IStream* st = NULL;
    GpBitmap* bmp = NULL;
    HBITMAP  hb = NULL;
    void*    p;

    if (!data || size == 0) return NULL;

    hg = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hg) return NULL;
    p = GlobalLock(hg);
    if (!p) { GlobalFree(hg); return NULL; }
    memcpy(p, data, size);
    GlobalUnlock(hg);

    if (FAILED(CreateStreamOnHGlobal(hg, TRUE, &st))) {
        GlobalFree(hg);
        return NULL;
    }
    if (GdipCreateBitmapFromStream(st, &bmp) == Ok && bmp) {
        GdipCreateHBITMAPFromBitmap(bmp, &hb, 0);
        GdipDisposeImage((GpImage*)bmp);
    }
    st->lpVtbl->Release(st);
    return hb;
}

static void ClearCache(void)
{
    if (g_CacheBmp) {
        DeleteObject(g_CacheBmp);
        g_CacheBmp = NULL;
    }
    g_CacheIndex = -1;
    g_CacheW = 0;
    g_CacheH = 0;
}

static void EnsureCache(int idx)
{
    Frame* f;
    HBITMAP hb;
    BYTE* bytes;
    DWORD size;

    if (idx == g_CacheIndex && g_CacheBmp) return;
    ClearCache();
    f = GetFrameAt(idx);
    if (!f) return;
    bytes = GetFrameBytes(f, &size);
    if (!bytes) return;
    hb = DecodeJpegToHBITMAP(bytes, size);
    free(bytes);
    if (hb) {
        g_CacheBmp = hb;
        g_CacheW = f->width;
        g_CacheH = f->height;
        g_CacheIndex = idx;
    }
}

/* ---------------------------------------------------------------- 截屏 */

static void ReleaseCaptureSurface(void)
{
    if (g_CapDC) {
        DeleteDC(g_CapDC);
        g_CapDC = NULL;
    }
    if (g_CapBmp) {
        DeleteObject(g_CapBmp);
        g_CapBmp = NULL;
    }
    g_CapBits = NULL;
    g_CapW = 0;
    g_CapH = 0;
}

static BOOL EnsureCaptureSurface(int w, int h)
{
    BITMAPINFO bi;

    if (g_CapDC && g_CapBmp && g_CapW == w && g_CapH == h)
        return TRUE;

    ReleaseCaptureSurface();

    g_CapDC = CreateCompatibleDC(NULL);
    if (!g_CapDC) return FALSE;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    g_CapBmp = CreateDIBSection(g_CapDC, &bi, DIB_RGB_COLORS, &g_CapBits, NULL, 0);
    if (!g_CapBmp || !g_CapBits) {
        ReleaseCaptureSurface();
        return FALSE;
    }
    SelectObject(g_CapDC, g_CapBmp);
    g_CapW = w;
    g_CapH = h;
    return TRUE;
}

static void CaptureFrame(void)
{
    int w, h;
    HDC hScreen;
    BYTE* data = NULL;
    DWORD size = 0;

    if (!g_Frames || g_Capacity <= 0 || g_IsPlayingBack || g_Paused) return;

    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return;
    if (!EnsureCaptureSurface(w, h)) return;

    hScreen = GetDC(NULL);
    if (!hScreen) return;
    BitBlt(g_CapDC, 0, 0, w, h, hScreen, 0, 0, SRCCOPY);
    ReleaseDC(NULL, hScreen);

    if (EncodeJpegFromBits(g_CapBits, w, h, w * 4, JPEG_QUALITY, &data, &size)) {
        DWORD now = TickNow();
        UINT interval = GetCaptureIntervalMs();
        DWORD limit = (DWORD)(interval * 4 + SESSION_GAP_MS + 1000);

        /* 睡眠 / 休眠 / 长时间暂停后再抓帧, 时间轴上会出现巨大空档;
           直接压成 3 秒, 否则回放时会在最后一屏上僵住整段时间 */
        if (g_LastCapTick != 0) {
            DWORD gap = now - g_LastCapTick;
            if (gap > limit) {
                g_TickOffset += (ULONGLONG)(gap - SESSION_GAP_MS);
                now = TickNow();
                RewriteIndex();
            }
        }
        g_LastCapTick = now;
        PushFrame(data, size, w, h, now);
    }
    else
        free(data);
}

/* ---------------------------------------------------------------- 容量审计 */

static size_t EstimateFrameBytes(void)
{
    int w, h;
    HDC hScreen;
    BYTE* data = NULL;
    DWORD size = 0;
    size_t result;

    if (g_Count > 0 && g_TotalBytes > 0)
        return g_TotalBytes / (size_t)g_Count;

    /* 尚无帧时现场探测一帧 */
    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0) return (size_t)200 * 1024;
    if (!EnsureCaptureSurface(w, h)) return (size_t)200 * 1024;

    hScreen = GetDC(NULL);
    if (hScreen) {
        BitBlt(g_CapDC, 0, 0, w, h, hScreen, 0, 0, SRCCOPY);
        ReleaseDC(NULL, hScreen);
    }
    if (EncodeJpegFromBits(g_CapBits, w, h, w * 4, JPEG_QUALITY, &data, &size)) {
        result = size;
        free(data);
        return result;
    }
    return (size_t)200 * 1024;
}

static BOOL AuditCapacity(int capacity, wchar_t* err, int cch)
{
    size_t per = EstimateFrameBytes();
    ULONGLONG need = (ULONGLONG)per * (ULONGLONG)capacity;
    wchar_t sNeed[64], sLimit[64], sPer[64];

    FormatBytes(need, sNeed, 64);
    FormatBytes(per, sPer, 64);

    if (g_StorageMode == STORE_MEMORY) {
        MEMORYSTATUSEX ms;
        ULONGLONG limit, total;
        ms.dwLength = sizeof(ms);
        if (!GlobalMemoryStatusEx(&ms)) return TRUE;
        total = ms.ullTotalPhys;
        limit = total / 10 * 6;
        if (need > limit) {
            wchar_t sTotal[64];
            FormatBytes(limit, sLimit, 64);
            FormatBytes(total, sTotal, 64);
            _snwprintf(err, cch,
                L"设置已超出内存上限，未应用。\n\n"
                L"预估占用: %s (单帧约 %s × %d 帧)\n"
                L"允许上限: %s (物理内存 %s 的 60%%)\n\n"
                L"请减少存储时长或降低存储帧率。",
                sNeed, sPer, capacity, sLimit, sTotal);
            err[cch - 1] = 0;
            return FALSE;
        }
    } else {
        ULARGE_INTEGER freeBytes, totalBytes, totalFree;
        ULONGLONG limit;
        if (!GetDiskFreeSpaceExW(L"C:\\", &freeBytes, &totalBytes, &totalFree))
            return TRUE;
        limit = freeBytes.QuadPart / 10 * 4;
        if (need > limit) {
            wchar_t sFree[64];
            FormatBytes(limit, sLimit, 64);
            FormatBytes(freeBytes.QuadPart, sFree, 64);
            _snwprintf(err, cch,
                L"设置已超出硬盘上限，未应用。\n\n"
                L"预估占用: %s (单帧约 %s × %d 帧)\n"
                L"允许上限: %s (C 盘剩余 %s 的 40%%)\n\n"
                L"请减少存储时长或降低存储帧率。",
                sNeed, sPer, capacity, sLimit, sFree);
            err[cch - 1] = 0;
            return FALSE;
        }
    }
    return TRUE;
}

/* ---------------------------------------------------------------- 托盘 */

static void UpdateTrayIcon(void)
{
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hMainWnd;
    nid.uID = ID_TRAYICON;
    nid.uFlags = NIF_ICON | NIF_TIP;
    nid.hIcon = g_Paused ? (g_hIconTrayGray ? g_hIconTrayGray : g_hIconTray) : g_hIconTray;
    if (g_Paused) {
        lstrcpynW(nid.szTip, L"ScreenReplayer - 已暂停 (点击恢复)", 128);
    } else {
        wchar_t tip[128];
        _snwprintf(tip, 128, L"ScreenReplayer - 记录中 (%d 分钟 / %d fps)",
                   g_StoreMinutes, g_Fps);
        tip[127] = 0;
        lstrcpynW(nid.szTip, tip, 128);
    }
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void InitTrayIcon(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = ID_TRAYICON;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = g_Paused ? (g_hIconTrayGray ? g_hIconTrayGray : g_hIconTray) : g_hIconTray;
    lstrcpynW(nid.szTip, L"ScreenReplayer", 128);
    Shell_NotifyIconW(NIM_ADD, &nid);
    UpdateTrayIcon();
}

static void RemoveTrayIcon(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = ID_TRAYICON;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void SetPaused(BOOL paused)
{
    if (g_Paused == paused) return;
    g_Paused = paused;
    if (g_Paused)
        KillTimer(g_hMainWnd, ID_TIMER_CAPTURE);
    else
        RestartCaptureTimer();
    UpdateTrayIcon();
}

static void ShowTrayMenu(HWND hwnd)
{
    POINT pt;
    HMENU menu;
    int cmd;

    GetCursorPos(&pt);
    menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"设置(&S)...");
    AppendMenuW(menu, MF_STRING, 2, L"立即回看(&P)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 3, g_Paused ? L"继续记录(&C)" : L"暂停记录(&T)");

    SetForegroundWindow(hwnd);
    cmd = (int)TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                              pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);

    if (cmd == 1) ShowSettings();
    else if (cmd == 2) StartPlayback();
    else if (cmd == 3) SetPaused(!g_Paused);
}

/* ---------------------------------------------------------------- 主窗口 */

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (g_TaskbarCreatedMsg && msg == g_TaskbarCreatedMsg) {
        InitTrayIcon(hwnd);
        return 0;
    }

    switch (msg) {
    case WM_TRAYICON:
        if ((UINT)lParam == WM_LBUTTONDBLCLK)
            ShowSettings();
        else if ((UINT)lParam == WM_LBUTTONUP)
            SetPaused(!g_Paused);
        else if ((UINT)lParam == WM_RBUTTONUP)
            ShowTrayMenu(hwnd);
        return 0;

    case WM_TIMER:
        if (wParam == ID_TIMER_CAPTURE)
            CaptureFrame();
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* ---------------------------------------------------------------- 快捷键 */

static void VkName(UINT vk, wchar_t* out, int cch)
{
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        out[0] = (wchar_t)vk;
        out[1] = 0;
        return;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        wsprintfW(out, L"F%u", vk - VK_F1 + 1);
        return;
    }
    switch (vk) {
    case VK_SPACE:    lstrcpynW(out, L"Space", cch); break;
    case VK_TAB:      lstrcpynW(out, L"Tab", cch); break;
    case VK_RETURN:   lstrcpynW(out, L"Enter", cch); break;
    case VK_ESCAPE:   lstrcpynW(out, L"Esc", cch); break;
    case VK_UP:       lstrcpynW(out, L"Up", cch); break;
    case VK_DOWN:     lstrcpynW(out, L"Down", cch); break;
    case VK_LEFT:     lstrcpynW(out, L"Left", cch); break;
    case VK_RIGHT:    lstrcpynW(out, L"Right", cch); break;
    case VK_HOME:     lstrcpynW(out, L"Home", cch); break;
    case VK_END:      lstrcpynW(out, L"End", cch); break;
    case VK_PRIOR:    lstrcpynW(out, L"PgUp", cch); break;
    case VK_NEXT:     lstrcpynW(out, L"PgDn", cch); break;
    case VK_INSERT:   lstrcpynW(out, L"Ins", cch); break;
    case VK_DELETE:   lstrcpynW(out, L"Del", cch); break;
    case VK_OEM_3:    lstrcpynW(out, L"`", cch); break;
    case VK_OEM_MINUS:lstrcpynW(out, L"-", cch); break;
    case VK_OEM_PLUS: lstrcpynW(out, L"=", cch); break;
    default:          wsprintfW(out, L"VK_%02X", vk); break;
    }
}

static void FormatHotkey(UINT mod, UINT vk, wchar_t* out, int cch)
{
    wchar_t key[32];
    out[0] = 0;
    if (mod & MOD_CONTROL) lstrcatW(out, L"Ctrl+");
    if (mod & MOD_SHIFT)   lstrcatW(out, L"Shift+");
    if (mod & MOD_ALT)     lstrcatW(out, L"Alt+");
    if (mod & MOD_WIN)     lstrcatW(out, L"Win+");
    VkName(vk, key, 32);
    lstrcatW(out, key);
}

static void ApplyHotkey(void)
{
    UnregisterHotKey(g_hMainWnd, HOTKEY_ID);
    RegisterHotKey(g_hMainWnd, HOTKEY_ID, g_HotkeyMod | MOD_NOREPEAT, g_HotkeyVk);
}

static void UpdateHotkeyButton(HWND hwnd)
{
    wchar_t text[64];
    int len;
    if (g_CapturingHotkey) {
        SetWindowTextW(GetDlgItem(hwnd, IDC_HOTKEY), L"请按下新的组合键... (Esc 取消)");
        return;
    }
    FormatHotkey(g_HotkeyMod, g_HotkeyVk, text, 64);
    len = lstrlenW(text);
    lstrcpynW(text + len, L"  [点击修改]", 64 - len);
    SetWindowTextW(GetDlgItem(hwnd, IDC_HOTKEY), text);
}

static LRESULT CALLBACK HotkeyCaptureProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    static const UINT modVks[] = {
        VK_CONTROL, VK_LCONTROL, VK_RCONTROL,
        VK_SHIFT,   VK_LSHIFT,   VK_RSHIFT,
        VK_MENU,    VK_LMENU,    VK_RMENU,
        VK_LWIN,    VK_RWIN
    };

    if (nCode == HC_ACTION && g_CapturingHotkey) {
        KBDLLHOOKSTRUCT* kb = (KBDLLHOOKSTRUCT*)lParam;
        if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
            UINT vk = kb->vkCode;
            UINT mod = 0;
            BOOL isMod = FALSE;
            int i;

            for (i = 0; i < (int)(sizeof(modVks) / sizeof(modVks[0])); i++) {
                if (vk == modVks[i]) { isMod = TRUE; break; }
            }
            if (isMod)
                return CallNextHookEx(g_hHotkeyHook, nCode, wParam, lParam);

            if (vk == VK_ESCAPE) {
                PostMessageW(g_hSettingsWnd, WM_CAPTURED_HOTKEY, 0, 0);
                return 1;
            }

            if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mod |= MOD_CONTROL;
            if (GetAsyncKeyState(VK_SHIFT)   & 0x8000) mod |= MOD_SHIFT;
            if (GetAsyncKeyState(VK_MENU)    & 0x8000) mod |= MOD_ALT;
            if ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000)
                mod |= MOD_WIN;

            g_CaptureMod = mod;
            g_CaptureVk = vk;
            if (mod == 0 && !(vk >= VK_F1 && vk <= VK_F24)) {
                PostMessageW(g_hSettingsWnd, WM_CAPTURED_HOTKEY, 2, 0);
            } else {
                PostMessageW(g_hSettingsWnd, WM_CAPTURED_HOTKEY, 1, 0);
            }
            return 1;
        }
    }
    return CallNextHookEx(g_hHotkeyHook, nCode, wParam, lParam);
}

/* ---------------------------------------------------------------- 设置窗口 */

static HWND MakeLabel(HWND parent, const wchar_t* text, int x, int y, int w)
{
    HWND h = CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE,
                           x, y, w, 22, parent, NULL, g_hInst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g_hFont, TRUE);
    return h;
}

static HWND MakeButton(HWND parent, const wchar_t* text, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowW(L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                           x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_hFont, TRUE);
    return c;
}

static HWND MakeEdit(HWND parent, const wchar_t* text, int x, int y, int w, int h,
                     int id, DWORD extra)
{
    HWND c = CreateWindowW(L"EDIT", text,
                           WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | extra,
                           x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_hFont, TRUE);
    return c;
}

static void PositionApplyButton(HWND hwnd)
{
    RECT rc;
    int w = 120, h = 36, x, y;

    GetClientRect(hwnd, &rc);
    x = rc.right - 24 - w;
    if (x < 24) x = 24;
    y = 202;
    MoveWindow(GetDlgItem(hwnd, IDC_APPLY), x, y, w, h, TRUE);
}

static void ShowSettings(void)
{
    if (IsWindow(g_hSettingsWnd)) {
        ShowWindow(g_hSettingsWnd, SW_SHOW);
        SetForegroundWindow(g_hSettingsWnd);
        return;
    }

    g_hSettingsWnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"ScreenReplayerSettings",
        SETTINGS_TITLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 450, 300,
        NULL, NULL, g_hInst, NULL);
}

static void ApplySettingsFromUI(HWND hwnd)
{
    wchar_t buf[64], err[512];
    int mins, fps, sel, cap;
    BOOL changed;

    GetWindowTextW(GetDlgItem(hwnd, IDC_MINUTES), buf, 64);
    mins = (int)wcstol(buf, NULL, 10);
    if (mins < 1) mins = 1;

    GetWindowTextW(GetDlgItem(hwnd, IDC_FPS), buf, 64);
    fps = (int)wcstol(buf, NULL, 10);
    if (fps < 1) fps = 1;
    if (fps > 10) fps = 10;

    sel = (int)SendMessageW(GetDlgItem(hwnd, IDC_STORE), CB_GETCURSEL, 0, 0);
    if (sel < 0) sel = 0;

    /* 以拟定参数做容量审计, 不通过则回退并报错 */
    {
        int oldMode = g_StorageMode;
        int oldMin = g_StoreMinutes;
        int oldFps = g_Fps;

        g_StorageMode = (sel == 1) ? STORE_DISK : STORE_MEMORY;
        g_StoreMinutes = mins;
        g_Fps = fps;
        cap = GetTargetCapacity();

        if (!AuditCapacity(cap, err, 512)) {
            g_StorageMode = oldMode;
            g_StoreMinutes = oldMin;
            g_Fps = oldFps;
            MessageBoxW(hwnd, err, L"设置不符合要求", MB_OK | MB_ICONERROR);
            return;
        }
    }

    changed = (mins != g_StoreMinutes || fps != g_Fps || sel != g_StorageMode);

    if (IsWindow(g_hPlaybackWnd))
        DestroyWindow(g_hPlaybackWnd);

    g_StoreMinutes = mins;
    g_Fps = fps;
    g_StorageMode = (sel == 1) ? STORE_DISK : STORE_MEMORY;

    wsprintfW(buf, L"%d", mins);
    SetWindowTextW(GetDlgItem(hwnd, IDC_MINUTES), buf);
    wsprintfW(buf, L"%d", fps);
    SetWindowTextW(GetDlgItem(hwnd, IDC_FPS), buf);
    SendMessageW(GetDlgItem(hwnd, IDC_STORE), CB_SETCURSEL, (WPARAM)sel, 0);

    RebuildBuffer();
    RestartCaptureTimer();
    SaveSettings();
    UpdateTrayIcon();

    if (changed)
        MessageBoxW(hwnd, L"设置已保存。\n录制缓冲已按新设置重排。",
                    APP_NAME, MB_OK | MB_ICONINFORMATION);
    else
        MessageBoxW(hwnd, L"设置已保存。", APP_NAME, MB_OK | MB_ICONINFORMATION);
}

static LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        wchar_t buf[16];

        MakeLabel(hwnd, L"存储时长:", 24, 26, 110);
        wsprintfW(buf, L"%d", g_StoreMinutes);
        MakeEdit(hwnd, buf, 150, 24, 70, 26, IDC_MINUTES, ES_NUMBER);
        MakeLabel(hwnd, L"分钟", 228, 26, 60);

        MakeLabel(hwnd, L"存储帧率:", 24, 72, 110);
        wsprintfW(buf, L"%d", g_Fps);
        MakeEdit(hwnd, buf, 150, 70, 70, 26, IDC_FPS, ES_NUMBER);
        MakeLabel(hwnd, L"fps (1-10)", 228, 72, 90);

        MakeLabel(hwnd, L"存储位置:", 24, 118, 110);
        {
            HWND cb = CreateWindowW(L"COMBOBOX", NULL,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                150, 116, 150, 200, hwnd, (HMENU)(INT_PTR)IDC_STORE, g_hInst, NULL);
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"内存存储");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"硬盘存储");
            SendMessageW(cb, CB_SETCURSEL,
                         (WPARAM)(g_StorageMode == STORE_DISK ? 1 : 0), 0);
            SendMessageW(cb, WM_SETFONT, (WPARAM)g_hFont, TRUE);
        }

        MakeLabel(hwnd, L"回看快捷键:", 24, 158, 110);
        MakeButton(hwnd, L"", 150, 154, 200, 30, IDC_HOTKEY);

        MakeButton(hwnd, L"应用设置", 24, 202, 120, 36, IDC_APPLY);

        UpdateHotkeyButton(hwnd);
        break;
    }

    case WM_SIZE:
        PositionApplyButton(hwnd);
        break;

    case WM_CAPTURED_HOTKEY:
        if (g_hHotkeyHook) {
            UnhookWindowsHookEx(g_hHotkeyHook);
            g_hHotkeyHook = NULL;
        }
        g_CapturingHotkey = FALSE;

        if (wParam == 1) {
            UINT oldMod = g_HotkeyMod, oldVk = g_HotkeyVk;
            g_HotkeyMod = g_CaptureMod;
            g_HotkeyVk = g_CaptureVk;
            UnregisterHotKey(g_hMainWnd, HOTKEY_ID);
            if (!RegisterHotKey(g_hMainWnd, HOTKEY_ID, g_HotkeyMod | MOD_NOREPEAT, g_HotkeyVk)) {
                g_HotkeyMod = oldMod;
                g_HotkeyVk = oldVk;
                RegisterHotKey(g_hMainWnd, HOTKEY_ID, g_HotkeyMod | MOD_NOREPEAT, g_HotkeyVk);
                MessageBoxW(hwnd, L"该快捷键已被其它程序占用, 请换一个。",
                            APP_NAME, MB_OK | MB_ICONWARNING);
            } else {
                SaveSettings();
            }
        } else if (wParam == 2) {
            MessageBoxW(hwnd,
                L"快捷键需包含 Ctrl / Alt / Shift / Win 之一\n(F1-F24 可以单独使用)。",
                APP_NAME, MB_OK | MB_ICONINFORMATION);
        }
        UpdateHotkeyButton(hwnd);
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_APPLY:
            ApplySettingsFromUI(hwnd);
            break;
        case IDC_HOTKEY:
            if (!g_CapturingHotkey) {
                g_CapturingHotkey = TRUE;
                UpdateHotkeyButton(hwnd);
                g_hHotkeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, HotkeyCaptureProc,
                                                  GetModuleHandleW(NULL), 0);
                if (!g_hHotkeyHook) {
                    g_CapturingHotkey = FALSE;
                    UpdateHotkeyButton(hwnd);
                    MessageBoxW(hwnd, L"无法进入快捷键录制状态。",
                                APP_NAME, MB_OK | MB_ICONERROR);
                }
            }
            break;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        break;

    case WM_DESTROY:
        if (g_hHotkeyHook) {
            UnhookWindowsHookEx(g_hHotkeyHook);
            g_hHotkeyHook = NULL;
        }
        g_CapturingHotkey = FALSE;
        g_hSettingsWnd = NULL;
        break;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

/* ---------------------------------------------------------------- 回看绘制 */

static void ReleasePlaybackBuffer(void)
{
    if (g_PbBmp) {
        DeleteObject(g_PbBmp);
        g_PbBmp = NULL;
    }
    if (g_PbDC) {
        DeleteDC(g_PbDC);
        g_PbDC = NULL;
    }
    g_PbW = 0;
    g_PbH = 0;
}

static BOOL EnsurePlaybackBuffer(HDC hdc, int w, int h)
{
    if (g_PbDC && g_PbBmp && g_PbW == w && g_PbH == h) return TRUE;
    ReleasePlaybackBuffer();
    if (w <= 0 || h <= 0) return FALSE;

    g_PbDC = CreateCompatibleDC(hdc);
    if (!g_PbDC) return FALSE;
    g_PbBmp = CreateCompatibleBitmap(hdc, w, h);
    if (!g_PbBmp) {
        DeleteDC(g_PbDC);
        g_PbDC = NULL;
        return FALSE;
    }
    SelectObject(g_PbDC, g_PbBmp);
    g_PbW = w;
    g_PbH = h;
    return TRUE;
}

static void UpdatePlaybackLabels(HWND hwnd)
{
    SetWindowTextW(GetDlgItem(hwnd, IDC_PLAY), g_Playing ? L"暂停" : L"播放");
}

static void SyncSeek(HWND hwnd)
{
    Frame* oldest = GetFrameAt(0);
    Frame* newest = GetFrameAt(g_Count - 1);
    DWORD span = (oldest && newest) ? (newest->tick - oldest->tick) : 0;
    int pos = 0;
    HWND seek = GetDlgItem(hwnd, IDC_SEEK);
    if (span > 0) pos = (int)((LONGLONG)g_PlayPosMs * 1000 / span);
    if (pos < 0) pos = 0;
    if (pos > 1000) pos = 1000;
    g_UpdatingSeek = TRUE;
    SendMessageW(seek, TBM_SETPOS, TRUE, pos);
    g_UpdatingSeek = FALSE;
}

static void SeekToPos(HWND hwnd, DWORD posMs)
{
    Frame* oldest = GetFrameAt(0);
    Frame* newest = GetFrameAt(g_Count - 1);
    DWORD span = (oldest && newest) ? (newest->tick - oldest->tick) : 0;
    DWORD target;
    int i;

    if (posMs > span) posMs = span;
    g_PlayPosMs = posMs;
    g_PlayIndex = 0;
    if (!oldest) return;
    target = oldest->tick + posMs;
    for (i = 0; i + 1 < g_Count; i++) {
        Frame* n = GetFrameAt(i + 1);
        if (n && n->tick <= target) g_PlayIndex = i + 1;
        else break;
    }
    g_LastTick = TickNow();
    InvalidateRect(hwnd, NULL, FALSE);
}

static void StepFrame(HWND hwnd, int delta)
{
    int n;
    Frame* f;
    Frame* oldest;
    if (g_Count <= 0) return;
    g_Playing = FALSE;
    n = g_PlayIndex + delta;
    if (n < 0) n = 0;
    if (n >= g_Count) n = g_Count - 1;
    g_PlayIndex = n;
    f = GetFrameAt(g_PlayIndex);
    oldest = GetFrameAt(0);
    g_PlayPosMs = (f && oldest) ? (f->tick - oldest->tick) : 0;
    g_LastTick = TickNow();
    UpdatePlaybackLabels(hwnd);
    SyncSeek(hwnd);
    InvalidateRect(hwnd, NULL, FALSE);
}

static void DrawFit(HDC dst, const RECT* area, HDC src, int sx, int sy, int sw, int sh)
{
    int aw = area->right - area->left;
    int ah = area->bottom - area->top;
    double scale;
    int dw, dh, dx, dy;

    if (aw <= 0 || ah <= 0 || sw <= 0 || sh <= 0) return;

    scale = (double)aw / sw;
    if ((double)sh * scale > ah) scale = (double)ah / sh;
    dw = (int)(sw * scale);
    dh = (int)(sh * scale);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    dx = area->left + (aw - dw) / 2;
    dy = area->top + (ah - dh) / 2;

    SetStretchBltMode(dst, HALFTONE);
    SetBrushOrgEx(dst, 0, 0, NULL);
    StretchBlt(dst, dx, dy, dw, dh, src, sx, sy, sw, sh, SRCCOPY);
}

static void InvalidateVideo(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    rc.bottom -= CTRL_BAR_H;
    if (rc.bottom < 1) rc.bottom = 1;
    InvalidateRect(hwnd, &rc, FALSE);
}

static void PaintPlayback(HWND hwnd, HDC hdc)
{
    RECT rc, video, bar, line;
    int barY;
    HBRUSH br;
    wchar_t info[160];

    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    if (!EnsurePlaybackBuffer(hdc, rc.right, rc.bottom)) return;

    barY = rc.bottom - CTRL_BAR_H;
    if (barY < 1) barY = 1;

    video.left = 0;
    video.top = 0;
    video.right = rc.right;
    video.bottom = barY;

    FillRect(g_PbDC, &video, (HBRUSH)GetStockObject(BLACK_BRUSH));

    info[0] = 0;

    if (g_Count > 0) {
        Frame* f;
        if (g_PlayIndex < 0) g_PlayIndex = 0;
        if (g_PlayIndex >= g_Count) g_PlayIndex = g_Count - 1;
        EnsureCache(g_PlayIndex);
        if (g_CacheBmp) {
            HDC imgDC = CreateCompatibleDC(g_PbDC);
            if (imgDC) {
                HBITMAP oldImg = (HBITMAP)SelectObject(imgDC, g_CacheBmp);
                DrawFit(g_PbDC, &video, imgDC, 0, 0, g_CacheW, g_CacheH);
                SelectObject(imgDC, oldImg);
                DeleteDC(imgDC);
            }
        }
        f = GetFrameAt(g_PlayIndex);
        if (f) {
            DWORD ago = (TickNow() - f->tick) / 1000;
            wsprintfW(info, L"第 %d/%d 帧   约 %u 秒前   %s%s",
                      g_PlayIndex + 1, g_Count, ago,
                      kSpeedText[g_SpeedIndex], g_Playing ? L"" : L"   已暂停");
        }
    } else {
        lstrcpynW(info, L"暂无录像", 160);
    }

    bar.left = 0;
    bar.top = barY;
    bar.right = rc.right;
    bar.bottom = rc.bottom;
    br = CreateSolidBrush(RGB(242, 242, 245));
    FillRect(g_PbDC, &bar, br);
    DeleteObject(br);

    line.left = 0;
    line.top = barY;
    line.right = rc.right;
    line.bottom = barY + 1;
    br = CreateSolidBrush(RGB(202, 202, 208));
    FillRect(g_PbDC, &line, br);
    DeleteObject(br);

    if (info[0]) {
        RECT tr = video;
        SIZE sz = { 0, 0 };
        HGDIOBJ oldFont = SelectObject(g_PbDC, g_hFont);

        tr.left += 16;
        tr.bottom -= 14;
        tr.top = tr.bottom - 28;

        SetBkMode(g_PbDC, TRANSPARENT);
        GetTextExtentPoint32W(g_PbDC, info, lstrlenW(info), &sz);

        /* 半透明黑底, 保证文字压在任意画面上都可读 */
        {
            GpGraphics* gp = NULL;
            if (GdipCreateFromHDC(g_PbDC, &gp) == Ok && gp) {
                GpSolidFill* fill = NULL;
                if (GdipCreateSolidFill(0x99000000, &fill) == Ok && fill) {
                    GdipSetCompositingMode(gp, CompositingModeSourceOver);
                    GdipFillRectangleI(gp, (GpBrush*)fill,
                                       tr.left - 8, tr.top - 6,
                                       sz.cx + 16, sz.cy + 12);
                    GdipDeleteBrush((GpBrush*)fill);
                }
                GdipDeleteGraphics(gp);
            }
        }

        SetTextColor(g_PbDC, RGB(255, 255, 255));
        DrawTextW(g_PbDC, info, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_BOTTOM);
        SelectObject(g_PbDC, oldFont);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, g_PbDC, 0, 0, SRCCOPY);
}

/* ---------------------------------------------------------------- 导出 MP4 */

static void ExportProgressPump(void)
{
    MSG m;
    LONG pos = 0;

    if (g_ExpTotal > 0)
        pos = (LONG)((LONGLONG)g_ExpDone * 1000 / g_ExpTotal);
    if (g_hExpBar)
        SendMessageW(g_hExpBar, PBM_SETPOS, (WPARAM)pos, 0);

    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) {
            PostQuitMessage(0);
            continue;
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

static LRESULT CALLBACK ExportWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        HWND st = CreateWindowW(L"STATIC", L"正在导出 MP4 视频，请稍候……",
                                WS_CHILD | WS_VISIBLE, 18, 16, 320, 22,
                                hwnd, NULL, g_hInst, NULL);
        SendMessageW(st, WM_SETFONT, (WPARAM)g_hFont, TRUE);

        g_hExpBar = CreateWindowW(PROGRESS_CLASSW, NULL,
                                  WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                  18, 46, 320, 20, hwnd, (HMENU)(INT_PTR)IDC_EXP_BAR,
                                  g_hInst, NULL);
        SendMessageW(g_hExpBar, PBM_SETRANGE32, 0, 1000);
        SendMessageW(g_hExpBar, PBM_SETPOS, 0, 0);

        {
            HWND bt = CreateWindowW(L"BUTTON", L"取消",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    142, 78, 72, 28, hwnd, (HMENU)(INT_PTR)IDC_EXP_CANCEL,
                                    g_hInst, NULL);
            SendMessageW(bt, WM_SETFONT, (WPARAM)g_hFont, TRUE);
        }
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_EXP_CANCEL)
            g_ExpCancel = TRUE;
        return 0;

    case WM_CLOSE:
        g_ExpCancel = TRUE;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowExportProgress(HWND owner, int total)
{
    RECT orc;
    int w = 360, h = 150, x, y;

    g_ExpTotal = total;
    g_ExpDone = 0;
    g_ExpCancel = FALSE;
    g_hExpBar = NULL;

    GetWindowRect(owner, &orc);
    x = orc.left + ((orc.right - orc.left) - w) / 2;
    y = orc.top + ((orc.bottom - orc.top) - h) / 2;

    g_hExpWnd = CreateWindowExW(WS_EX_TOPMOST, L"ScreenReplayerExport",
                                L"导出 MP4", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                x, y, w, h, owner, NULL, g_hInst, NULL);
    if (g_hExpWnd) {
        ShowWindow(g_hExpWnd, SW_SHOW);
        UpdateWindow(g_hExpWnd);
    }
}

static void HideExportProgress(void)
{
    if (g_hExpWnd) {
        DestroyWindow(g_hExpWnd);
        g_hExpWnd = NULL;
    }
    g_hExpBar = NULL;
}

typedef HRESULT (WINAPI *PFN_MFCreateSinkWriterFromURL)(LPCWSTR, IMFByteStream*,
                                                        IMFAttributes*, IMFSinkWriter**);

static void SetAttrSize(IMFAttributes* p, REFGUID key, UINT32 w, UINT32 h)
{
    p->lpVtbl->SetUINT64(p, key, ((UINT64)w << 32) | (UINT64)h);
}

static void SetAttrRatio(IMFAttributes* p, REFGUID key, UINT32 n, UINT32 d)
{
    p->lpVtbl->SetUINT64(p, key, ((UINT64)n << 32) | (UINT64)d);
}

static BOOL DoExportVideo(const wchar_t* path, int total)
{
    HMODULE hMfRw;
    PFN_MFCreateSinkWriterFromURL pfnCreate;
    IMFAttributes* attrs = NULL;
    IMFSinkWriter* writer = NULL;
    IMFMediaType* outType = NULL;
    IMFMediaType* inType = NULL;
    DWORD stream = 0;
    HRESULT hr = E_FAIL;
    BOOL ok = FALSE;
    int W, H, i, fps, y;
    LONGLONG rtStart = 0, rtDur;
    UINT32 bitrate;
    HDC tdc = NULL;
    HBITMAP tBmp = NULL, oldT = NULL;
    void* tBits = NULL;
    BITMAPINFO bi;
    Frame* f0;
    size_t frameBytes;

    f0 = GetFrameAt(0);
    if (!f0) return FALSE;
    W = f0->width & ~1;
    H = f0->height & ~1;
    if (W <= 0 || H <= 0) return FALSE;

    fps = (g_Fps > 0) ? g_Fps : DEFAULT_FPS;
    rtDur = 10000000LL / fps;
    frameBytes = (size_t)W * H * 4;

    bitrate = (UINT32)((LONGLONG)W * H * fps / 4);
    if (bitrate < 2000000u) bitrate = 2000000u;
    if (bitrate > 25000000u) bitrate = 25000000u;

    hMfRw = LoadLibraryW(L"mfreadwrite.dll");
    if (!hMfRw) return FALSE;
    pfnCreate = (PFN_MFCreateSinkWriterFromURL)
        (void*)GetProcAddress(hMfRw, "MFCreateSinkWriterFromURL");
    if (!pfnCreate) { FreeLibrary(hMfRw); return FALSE; }

    hr = pfnCreate(path, NULL, attrs, &writer);
    if (FAILED(hr) || !writer) goto cleanup;

    if (FAILED(MFCreateMediaType(&outType))) goto cleanup;
    outType->lpVtbl->SetGUID(outType, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    outType->lpVtbl->SetGUID(outType, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    outType->lpVtbl->SetUINT32(outType, &MF_MT_AVG_BITRATE, bitrate);
    outType->lpVtbl->SetUINT32(outType, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    SetAttrSize((IMFAttributes*)outType, &MF_MT_FRAME_SIZE, (UINT32)W, (UINT32)H);
    SetAttrRatio((IMFAttributes*)outType, &MF_MT_FRAME_RATE, (UINT32)fps, 1);
    SetAttrRatio((IMFAttributes*)outType, &MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = writer->lpVtbl->AddStream(writer, outType, &stream);
    if (FAILED(hr)) goto cleanup;

    if (FAILED(MFCreateMediaType(&inType))) goto cleanup;
    inType->lpVtbl->SetGUID(inType, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    inType->lpVtbl->SetGUID(inType, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    inType->lpVtbl->SetUINT32(inType, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    inType->lpVtbl->SetUINT32(inType, &MF_MT_DEFAULT_STRIDE, (UINT32)(W * 4));
    SetAttrSize((IMFAttributes*)inType, &MF_MT_FRAME_SIZE, (UINT32)W, (UINT32)H);
    SetAttrRatio((IMFAttributes*)inType, &MF_MT_FRAME_RATE, (UINT32)fps, 1);
    SetAttrRatio((IMFAttributes*)inType, &MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = writer->lpVtbl->SetInputMediaType(writer, stream, inType, NULL);
    if (FAILED(hr)) goto cleanup;

    hr = writer->lpVtbl->BeginWriting(writer);
    if (FAILED(hr)) goto cleanup;

    /* 目标 DIB: 32bpp, 自下而上(GDI StretchBlt 的输出布局) */
    tdc = CreateCompatibleDC(NULL);
    if (!tdc) goto cleanup;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    tBmp = CreateDIBSection(tdc, &bi, DIB_RGB_COLORS, &tBits, NULL, 0);
    if (!tBmp || !tBits) goto cleanup;
    oldT = (HBITMAP)SelectObject(tdc, tBmp);
    SetStretchBltMode(tdc, HALFTONE);
    SetBrushOrgEx(tdc, 0, 0, NULL);

    for (i = 0; i < total; i++) {
        Frame* f = GetFrameAt(i);
        BYTE* bytes;
        DWORD size;

        if (g_ExpCancel) break;
        if (!f) break;

        bytes = GetFrameBytes(f, &size);
        if (bytes) {
            HBITMAP hb = DecodeJpegToHBITMAP(bytes, size);
            free(bytes);
            if (hb) {
                HDC sdc = CreateCompatibleDC(tdc);
                if (sdc) {
                    HBITMAP oldS = (HBITMAP)SelectObject(sdc, hb);
                    int sw = f->width > 0 ? f->width : W;
                    int sh = f->height > 0 ? f->height : H;
                    StretchBlt(tdc, 0, 0, W, H, sdc, 0, 0, sw, sh, SRCCOPY);
                    SelectObject(sdc, oldS);
                    DeleteDC(sdc);
                }
                DeleteObject(hb);
            }
        }

        {
            IMFMediaBuffer* mbuf = NULL;
            IMFSample* smp = NULL;
            if (SUCCEEDED(MFCreateMemoryBuffer((DWORD)frameBytes, &mbuf))) {
                BYTE* p = NULL;
                DWORD maxLen = 0;
                if (SUCCEEDED(mbuf->lpVtbl->Lock(mbuf, &p, &maxLen, NULL))) {
                    const int stride = W * 4;
                    /* DIB 自下而上 → 媒体缓冲按自上而下写入, 修正导出画面上下颠倒 */
                    for (y = 0; y < H; y++)
                        memcpy(p + (size_t)y * stride,
                               (BYTE*)tBits + (size_t)(H - 1 - y) * stride, (size_t)stride);
                    mbuf->lpVtbl->Unlock(mbuf);
                    mbuf->lpVtbl->SetCurrentLength(mbuf, (DWORD)frameBytes);
                    if (SUCCEEDED(MFCreateSample(&smp))) {
                        smp->lpVtbl->AddBuffer(smp, mbuf);
                        smp->lpVtbl->SetSampleTime(smp, rtStart);
                        smp->lpVtbl->SetSampleDuration(smp, rtDur);
                        if (FAILED(writer->lpVtbl->WriteSample(writer, stream, smp))) {
                            smp->lpVtbl->Release(smp);
                            mbuf->lpVtbl->Release(mbuf);
                            goto cleanup;
                        }
                        smp->lpVtbl->Release(smp);
                    }
                }
                mbuf->lpVtbl->Release(mbuf);
            }
        }

        rtStart += rtDur;
        g_ExpDone++;
        if ((i % 3) == 0) ExportProgressPump();
    }

    if (!g_ExpCancel) {
        hr = writer->lpVtbl->Finalize(writer);
        ok = SUCCEEDED(hr);
    }

cleanup:
    if (tdc) {
        if (oldT) SelectObject(tdc, oldT);
        if (tBmp) DeleteObject(tBmp);
        DeleteDC(tdc);
    }
    if (inType) inType->lpVtbl->Release(inType);
    if (outType) outType->lpVtbl->Release(outType);
    if (writer) writer->lpVtbl->Release(writer);
    if (attrs) attrs->lpVtbl->Release(attrs);
    FreeLibrary(hMfRw);
    return ok;
}

static void ExportVideo(HWND owner)
{
    wchar_t path[MAX_PATH];
    OPENFILENAMEW ofn;
    SYSTEMTIME st;
    BOOL ok;
    int total = g_Count;

    if (total <= 0) {
        MessageBoxW(owner, L"暂无可导出的录像。", APP_NAME, MB_OK | MB_ICONINFORMATION);
        return;
    }

    GetLocalTime(&st);
    wsprintfW(path, L"ScreenReplayer_%04d%02d%02d_%02d%02d%02d.mp4",
              st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    {
        wchar_t desktop[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop)) &&
            desktop[0]) {
            wsprintfW(path, L"%s\\ScreenReplayer_%04d%02d%02d_%02d%02d%02d.mp4",
                      desktop, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        }
    }

    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"MP4 视频\0*.mp4\0所有文件\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"mp4";
    ofn.lpstrTitle = L"导出为 MP4 视频";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (!GetSaveFileNameW(&ofn)) return;

    ShowExportProgress(owner, total);
    ok = DoExportVideo(path, total);
    HideExportProgress();

    if (ok) {
        wchar_t msg[MAX_PATH + 64];
        wsprintfW(msg, L"导出完成:\n%s", path);
        MessageBoxW(owner, msg, APP_NAME, MB_OK | MB_ICONINFORMATION);
    } else if (g_ExpCancel) {
        DeleteFileW(path);
        MessageBoxW(owner, L"已取消导出。", APP_NAME, MB_OK | MB_ICONINFORMATION);
    } else {
        DeleteFileW(path);
        MessageBoxW(owner,
            L"导出失败。\n\n可能原因: 系统缺少 H.264 编码器(Windows 7 及以上通常自带), "
            L"或目标文件被占用。",
            APP_NAME, MB_OK | MB_ICONERROR);
    }
}

/* ---------------------------------------------------------------- 回看窗口 */

static LRESULT CALLBACK PlaybackWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        HWND ctl;
        int i;

        g_IsPlayingBack = TRUE;
        g_Playing = (g_Count > 0);
        g_PlayIndex = 0;
        g_PlayPosMs = 0;
        g_SpeedIndex = 2;
        g_Speed = kSpeeds[g_SpeedIndex];
        g_LastTick = TickNow();

        MakeButton(hwnd, L"暂停", 10, 8, 78, 32, IDC_PLAY);

        ctl = CreateWindowW(L"COMBOBOX", NULL,
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                            96, 10, 86, 220, hwnd, (HMENU)(INT_PTR)IDC_SPEED, g_hInst, NULL);
        for (i = 0; i < SPEED_COUNT; i++)
            SendMessageW(ctl, CB_ADDSTRING, 0, (LPARAM)kSpeedText[i]);
        SendMessageW(ctl, CB_SETCURSEL, (WPARAM)g_SpeedIndex, 0);
        SendMessageW(ctl, WM_SETFONT, (WPARAM)g_hFont, TRUE);

        ctl = CreateWindowW(TRACKBAR_CLASSW, NULL,
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
                            0, 12, 200, 26, hwnd, (HMENU)(INT_PTR)IDC_SEEK, g_hInst, NULL);
        SendMessageW(ctl, TBM_SETRANGE, TRUE, MAKELONG(0, 1000));
        SendMessageW(ctl, TBM_SETPOS, TRUE, 0);

        MakeButton(hwnd, L"导出视频", 0, 8, 108, 32, IDC_EXPORT);
        MakeButton(hwnd, L"退出回看", 0, 8, 92, 32, IDC_EXIT);

        SetTimer(hwnd, ID_TIMER_PLAYBACK, PLAYBACK_TICK_MS, NULL);
        UpdatePlaybackLabels(hwnd);
        break;
    }

    case WM_SIZE: {
        RECT rc;
        int barY, seekW;

        ReleasePlaybackBuffer();
        GetClientRect(hwnd, &rc);
        barY = rc.bottom - CTRL_BAR_H;
        if (barY < 1) barY = 1;

        MoveWindow(GetDlgItem(hwnd, IDC_PLAY),   10, barY + 8, 78, 32, TRUE);
        MoveWindow(GetDlgItem(hwnd, IDC_SPEED),  96, barY + 10, 86, 220, TRUE);

        seekW = rc.right - 192 - 230;
        if (seekW < 80) seekW = 80;
        MoveWindow(GetDlgItem(hwnd, IDC_SEEK), 192, barY + 12, seekW, 26, TRUE);

        MoveWindow(GetDlgItem(hwnd, IDC_EXPORT), rc.right - 210, barY + 8, 108, 32, TRUE);
        MoveWindow(GetDlgItem(hwnd, IDC_EXIT),   rc.right - 96,  barY + 8, 86, 32, TRUE);
        break;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = 620;
        mmi->ptMinTrackSize.y = 300;
        return 0;
    }

    case WM_TIMER:
        if (wParam == ID_TIMER_PLAYBACK) {
            if (g_Playing && g_Count > 0) {
                Frame* oldest = GetFrameAt(0);
                Frame* newest = GetFrameAt(g_Count - 1);
                DWORD span = (oldest && newest) ? (newest->tick - oldest->tick) : 0;
                DWORD now = TickNow();
                DWORD dt = now - g_LastTick;
                DWORD target;
                int before = g_PlayIndex;

                g_LastTick = now;
                if (dt > 500) dt = 500;

                g_PlayPosMs = (DWORD)(g_PlayPosMs + (DWORD)(dt * g_Speed));
                if (g_PlayPosMs >= span) {
                    g_PlayPosMs = span;
                    g_Playing = FALSE;
                    UpdatePlaybackLabels(hwnd);
                }

                target = oldest ? (oldest->tick + g_PlayPosMs) : 0;
                while (g_PlayIndex + 1 < g_Count) {
                    Frame* n = GetFrameAt(g_PlayIndex + 1);
                    if (n && n->tick <= target) g_PlayIndex++;
                    else break;
                }
                while (g_PlayIndex > 0) {
                    Frame* c = GetFrameAt(g_PlayIndex);
                    if (c && c->tick > target) g_PlayIndex--;
                    else break;
                }

                SyncSeek(hwnd);
                if (g_PlayIndex != before || !g_Playing)
                    InvalidateVideo(hwnd);
            }
            return 0;
        }
        break;

    case WM_HSCROLL:
        if ((HWND)lParam == GetDlgItem(hwnd, IDC_SEEK) && !g_UpdatingSeek) {
            Frame* oldest = GetFrameAt(0);
            Frame* newest = GetFrameAt(g_Count - 1);
            DWORD span = (oldest && newest) ? (newest->tick - oldest->tick) : 0;
            int pos = (int)SendMessageW(GetDlgItem(hwnd, IDC_SEEK), TBM_GETPOS, 0, 0);
            DWORD posMs = (DWORD)((LONGLONG)span * pos / 1000);
            g_Playing = FALSE;
            UpdatePlaybackLabels(hwnd);
            SeekToPos(hwnd, posMs);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_PLAY:
            g_Playing = !g_Playing;
            if (g_Playing) {
                Frame* oldest = GetFrameAt(0);
                Frame* newest = GetFrameAt(g_Count - 1);
                DWORD span = (oldest && newest) ? (newest->tick - oldest->tick) : 0;
                if (g_PlayPosMs >= span) {
                    g_PlayPosMs = 0;
                    g_PlayIndex = 0;
                }
                g_LastTick = TickNow();
            }
            UpdatePlaybackLabels(hwnd);
            InvalidateVideo(hwnd);
            break;

        case IDC_SPEED:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW(GetDlgItem(hwnd, IDC_SPEED), CB_GETCURSEL, 0, 0);
                if (sel >= 0 && sel < SPEED_COUNT) {
                    g_SpeedIndex = sel;
                    g_Speed = kSpeeds[sel];
                    g_LastTick = TickNow();
                    InvalidateVideo(hwnd);
                }
            }
            break;

        case IDC_EXPORT: {
            BOOL wasPlaying = g_Playing;
            g_Playing = FALSE;
            KillTimer(hwnd, ID_TIMER_PLAYBACK);
            UpdatePlaybackLabels(hwnd);
            ExportVideo(hwnd);
            SetTimer(hwnd, ID_TIMER_PLAYBACK, PLAYBACK_TICK_MS, NULL);
            g_Playing = wasPlaying;
            g_LastTick = TickNow();
            UpdatePlaybackLabels(hwnd);
            break;
        }

        case IDC_EXIT:
            DestroyWindow(hwnd);
            break;
        }
        break;

    case WM_KEYDOWN:
        if (wParam == VK_SPACE) {
            SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_PLAY, BN_CLICKED), 0);
        } else if (wParam == VK_LEFT) {
            StepFrame(hwnd, -1);
        } else if (wParam == VK_RIGHT) {
            StepFrame(hwnd, 1);
        } else if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintPlayback(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, ID_TIMER_PLAYBACK);
        ClearCache();
        ReleasePlaybackBuffer();
        g_hPlaybackWnd = NULL;
        StopPlayback();
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

static void StartPlayback(void)
{
    int sw, sh, w, h, x, y;

    if (!g_Frames || g_Count == 0) {
        MessageBoxW(g_hMainWnd, L"暂无录像数据, 请稍后再试。", APP_NAME,
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (IsWindow(g_hPlaybackWnd)) {
        ShowWindow(g_hPlaybackWnd, SW_RESTORE);
        SetForegroundWindow(g_hPlaybackWnd);
        return;
    }

    KillTimer(g_hMainWnd, ID_TIMER_CAPTURE);
    g_IsPlayingBack = TRUE;

    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    w = sw * 3 / 4;
    h = sh * 3 / 4;
    if (w < 700) w = 700;
    if (h < 460) h = 460;
    x = (sw - w) / 2;
    y = (sh - h) / 2;

    g_hPlaybackWnd = CreateWindowExW(WS_EX_TOPMOST, L"ScreenReplayerPlayback",
        PLAYBACK_TITLE,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
        x, y, w, h, NULL, NULL, g_hInst, NULL);

    if (!g_hPlaybackWnd)
        StopPlayback();
}

static void StopPlayback(void)
{
    g_IsPlayingBack = FALSE;
    RestartCaptureTimer();
}

static void RestartCaptureTimer(void)
{
    KillTimer(g_hMainWnd, ID_TIMER_CAPTURE);
    if (!g_IsPlayingBack && !g_Paused)
        SetTimer(g_hMainWnd, ID_TIMER_CAPTURE, GetCaptureIntervalMs(), NULL);
}

/* ---------------------------------------------------------------- 入口 */

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    MSG msg;
    WNDCLASSEXW wc;
    GdiplusStartupInput gsi;
    HDC hScreen;
    int dpi;

    (void)hPrevInstance; (void)lpCmdLine; (void)nCmdShow;

    g_hInst = hInstance;

    g_hMutex = CreateMutexW(NULL, TRUE, L"ScreenReplayer_SingleInstance_v4");
    if (g_hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"ScreenReplayer 已经在运行。", APP_NAME, MB_OK | MB_ICONINFORMATION);
        CloseHandle(g_hMutex);
        return 0;
    }

    SetProcessDPIAware();
    InitCommonControls();

    g_EpochBase = NowMs() - 1000000000ULL;

    hScreen = GetDC(NULL);
    dpi = hScreen ? GetDeviceCaps(hScreen, LOGPIXELSY) : 96;
    if (hScreen) ReleaseDC(NULL, hScreen);
    g_hFont = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
    if (!g_hFont) g_hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    g_hIconApp = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                   0, 0, LR_DEFAULTSIZE | LR_SHARED);
    g_hIconTray = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_TRAY), IMAGE_ICON,
                                    0, 0, LR_DEFAULTSIZE | LR_SHARED);
    g_hIconTrayGray = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_TRAY_GRAY), IMAGE_ICON,
                                       0, 0, LR_DEFAULTSIZE | LR_SHARED);
    if (!g_hIconApp) g_hIconApp = LoadIconW(NULL, IDI_APPLICATION);
    if (!g_hIconTray) g_hIconTray = g_hIconApp;
    if (!g_hIconTrayGray) g_hIconTrayGray = g_hIconTray;

    ZeroMemory(&gsi, sizeof(gsi));
    gsi.GdiplusVersion = 1;
    if (GdiplusStartup(&g_GdiplusToken, &gsi, NULL) != Ok) {
        MessageBoxW(NULL, L"GDI+ 初始化失败, 程序无法运行。", APP_NAME, MB_OK | MB_ICONERROR);
        return 0;
    }

    MFStartup(MF_VERSION, MFSTARTUP_FULL);

    LoadSettings();
    BuildCacheDir();

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = g_hIconApp;
    wc.hIconSm = g_hIconApp;
    wc.lpszClassName = L"ScreenReplayerMain";
    if (!RegisterClassExW(&wc)) return 0;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SettingsWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = g_hIconApp;
    wc.hIconSm = g_hIconApp;
    wc.lpszClassName = L"ScreenReplayerSettings";
    if (!RegisterClassExW(&wc)) return 0;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PlaybackWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = g_hIconApp;
    wc.hIconSm = g_hIconApp;
    wc.lpszClassName = L"ScreenReplayerPlayback";
    if (!RegisterClassExW(&wc)) return 0;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ExportWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = g_hIconApp;
    wc.hIconSm = g_hIconApp;
    wc.lpszClassName = L"ScreenReplayerExport";
    if (!RegisterClassExW(&wc)) return 0;

    g_hMainWnd = CreateWindowExW(0, L"ScreenReplayerMain", APP_NAME, WS_OVERLAPPED,
                                 0, 0, 0, 0, NULL, NULL, hInstance, NULL);
    if (!g_hMainWnd) return 0;

    g_TaskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    RebuildBuffer();
    if (g_StorageMode == STORE_DISK && g_Count > 0)
        InsertSessionGap();

    InitTrayIcon(g_hMainWnd);
    ApplyHotkey();
    RestartCaptureTimer();

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_HOTKEY) {
            if (msg.wParam == HOTKEY_ID) StartPlayback();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(g_hMainWnd, ID_TIMER_CAPTURE);
    UnregisterHotKey(g_hMainWnd, HOTKEY_ID);
    RemoveTrayIcon(g_hMainWnd);
    FreeFrameArray();
    ReleaseCaptureSurface();
    ReleasePlaybackBuffer();
    if (g_hFont) DeleteObject(g_hFont);
    MFShutdown();
    GdiplusShutdown(g_GdiplusToken);
    if (g_hMutex) CloseHandle(g_hMutex);

    return (int)msg.wParam;
}