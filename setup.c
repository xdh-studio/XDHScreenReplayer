/*
 * ScreenReplayer 安装程序
 *
 * 流程:
 *   1. "制作人声明" 弹窗
 *   2. "软件介绍" 弹窗(确认/取消, 取消即退出)
 *   3. 释放 ScreenReplayer.exe 与 uninstall.exe 到 C 盘安装目录
 *   4. ScreenReplayer.exe 加入自启动项(HKCU\...\Run)
 *   5. uninstall.exe 写入注册表卸载项(HKCU\...\Uninstall\ScreenReplayer)
 *   6. "安装成功" 弹窗, 并运行已释放的 ScreenReplayer.exe
 */

#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>

#define APP_NAME  L"ScreenReplayer"
#define PUBLISHER L"徐小小的电子制作"
#define APP_VER   L"1.0.0"

#define RES_APP_EXE    101
#define RES_UNINST_EXE 102

static BOOL ExtractResource(int id, const wchar_t* path)
{
    HRSRC   hr;
    HGLOBAL hg;
    void*   p;
    DWORD   size;
    DWORD   written = 0;
    HANDLE  f;
    BOOL    ok = FALSE;

    hr = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!hr) return FALSE;
    hg = LoadResource(NULL, hr);
    if (!hg) return FALSE;
    p = LockResource(hg);
    size = SizeofResource(NULL, hr);
    if (!p || size == 0) return FALSE;

    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ok = WriteFile(f, p, size, &written, NULL) && written == size;
    CloseHandle(f);
    if (!ok) DeleteFileW(path);
    return ok;
}

static void MakeInstallDir(wchar_t* dir, int cch)
{
    wchar_t pf[MAX_PATH];

    pf[0] = 0;
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, 0, pf)) && pf[0]) {
        _snwprintf(dir, cch, L"%s\\ScreenReplayer", pf);
        dir[cch - 1] = 0;
        if (CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS)
            return;
    }

    lstrcpynW(dir, L"C:\\ScreenReplayer", cch);
    CreateDirectoryW(dir, NULL);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int nShow)
{
    wchar_t dir[MAX_PATH];
    wchar_t exePath[MAX_PATH];
    wchar_t uninstPath[MAX_PATH];
    wchar_t cmd[MAX_PATH * 2];
    HKEY  key;
    DWORD noModify = 1;

    (void)hInst; (void)hPrev; (void)cmdLine; (void)nShow;

    MessageBoxW(NULL, L"本软件由 @徐小小的电子制作 制作", L"制作人声明",
                MB_OK | MB_ICONINFORMATION);

    if (MessageBoxW(NULL,
            L"使用滚动方式对屏幕内容进行记录。\n\n"
            L"点击“确认”开始安装，点击“取消”立即退出安装程序。",
            L"软件介绍", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
        return 0;

    MakeInstallDir(dir, MAX_PATH);
    if (GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(NULL, L"创建安装目录失败，请检查磁盘权限。", L"提示",
                    MB_OK | MB_ICONERROR);
        return 0;
    }

    _snwprintf(exePath, MAX_PATH, L"%s\\ScreenReplayer.exe", dir);
    exePath[MAX_PATH - 1] = 0;
    _snwprintf(uninstPath, MAX_PATH, L"%s\\uninstall.exe", dir);
    uninstPath[MAX_PATH - 1] = 0;

    if (!ExtractResource(RES_APP_EXE, exePath) ||
        !ExtractResource(RES_UNINST_EXE, uninstPath)) {
        MessageBoxW(NULL, L"释放程序文件失败。", L"提示", MB_OK | MB_ICONERROR);
        return 0;
    }

    /* 自启动项 */
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
        _snwprintf(cmd, MAX_PATH * 2, L"\"%s\"", exePath);
        cmd[MAX_PATH * 2 - 1] = 0;
        RegSetValueExW(key, L"ScreenReplayer", 0, REG_SZ,
                       (const BYTE*)cmd, (DWORD)((lstrlenW(cmd) + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }

    /* 卸载注册项 */
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ScreenReplayer",
            0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(key, L"DisplayName", 0, REG_SZ, (const BYTE*)APP_NAME,
                       (DWORD)((lstrlenW(APP_NAME) + 1) * sizeof(wchar_t)));
        RegSetValueExW(key, L"DisplayVersion", 0, REG_SZ, (const BYTE*)APP_VER,
                       (DWORD)((lstrlenW(APP_VER) + 1) * sizeof(wchar_t)));
        RegSetValueExW(key, L"Publisher", 0, REG_SZ, (const BYTE*)PUBLISHER,
                       (DWORD)((lstrlenW(PUBLISHER) + 1) * sizeof(wchar_t)));
        RegSetValueExW(key, L"DisplayIcon", 0, REG_SZ, (const BYTE*)exePath,
                       (DWORD)((lstrlenW(exePath) + 1) * sizeof(wchar_t)));
        RegSetValueExW(key, L"InstallLocation", 0, REG_SZ, (const BYTE*)dir,
                       (DWORD)((lstrlenW(dir) + 1) * sizeof(wchar_t)));
        _snwprintf(cmd, MAX_PATH * 2, L"\"%s\"", uninstPath);
        cmd[MAX_PATH * 2 - 1] = 0;
        RegSetValueExW(key, L"UninstallString", 0, REG_SZ, (const BYTE*)cmd,
                       (DWORD)((lstrlenW(cmd) + 1) * sizeof(wchar_t)));
        RegSetValueExW(key, L"NoModify", 0, REG_DWORD, (const BYTE*)&noModify, sizeof(DWORD));
        RegSetValueExW(key, L"NoRepair", 0, REG_DWORD, (const BYTE*)&noModify, sizeof(DWORD));
        RegCloseKey(key);
    }

    MessageBoxW(NULL, L"安装成功", L"提示", MB_OK | MB_ICONINFORMATION);

    ShellExecuteW(NULL, L"open", exePath, NULL, dir, SW_SHOWNORMAL);

    return 0;
}