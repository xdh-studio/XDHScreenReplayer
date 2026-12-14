/*
 * ScreenReplayer 卸载程序
 *
 * 关闭正在运行的 ScreenReplayer, 清除自启动项与卸载注册项,
 * 删除安装目录(通过延时 cmd 完成自身删除)。
 */

#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

#define APP_NAME L"ScreenReplayer"

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int nShow)
{
    wchar_t dir[MAX_PATH];
    wchar_t* p;
    wchar_t cmd[MAX_PATH * 2];
    HWND hwnd;

    (void)hInst; (void)hPrev; (void)cmdLine; (void)nShow;

    if (MessageBoxW(NULL, L"确定要卸载 ScreenReplayer 吗？", L"卸载 ScreenReplayer",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 0;

    /* 关闭正在运行的主程序 */
    hwnd = FindWindowW(L"ScreenReplayerMain", NULL);
    if (hwnd) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        Sleep(600);
    }

    /* 自启动项 */
    RegDeleteKeyValueW(HKEY_CURRENT_USER,
                       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                       L"ScreenReplayer");

    /* 卸载注册项 */
    RegDeleteKeyW(HKEY_CURRENT_USER,
                  L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ScreenReplayer");

    /* 安装目录(自身所在目录) */
    dir[0] = 0;
    if (!GetModuleFileNameW(NULL, dir, MAX_PATH)) return 0;
    p = wcsrchr(dir, L'\\');
    if (p) *p = 0;

    DeleteFileW(L"C:\\Program Files\\ScreenReplayer\\ScreenReplayer.exe");

    _snwprintf(cmd, MAX_PATH * 2,
               L"/c ping 127.0.0.1 -n 3 >nul & del /f /q \"%s\\*.*\" & rmdir \"%s\"",
               dir, dir);
    cmd[MAX_PATH * 2 - 1] = 0;
    ShellExecuteW(NULL, L"open", L"cmd.exe", cmd, NULL, SW_HIDE);

    MessageBoxW(NULL, L"卸载完成。", L"提示", MB_OK | MB_ICONINFORMATION);
    return 0;
}