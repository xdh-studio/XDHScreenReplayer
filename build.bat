@echo off
setlocal
cd /d "%~dp0"

windres app.rc -O coff -o app_res.o || goto fail

gcc ScreenReplayer.c app_res.o -o ScreenReplayer.exe -DUNICODE -D_UNICODE -mwindows -O2 -Wall ^
    -lgdiplus -lole32 -lcomctl32 -lshell32 -luser32 -lgdi32 -lcomdlg32 ^
    -lmfplat -lmfuuid -luuid || goto fail

gcc uninstall.c -o uninstall.exe -DUNICODE -D_UNICODE -mwindows -O2 -Wall ^
    -ladvapi32 -lshell32 -luser32 || goto fail

windres setup.rc -O coff -o setup_res.o || goto fail

gcc setup.c setup_res.o -o ScreenReplayer_Setup.exe -DUNICODE -D_UNICODE -mwindows -O2 -Wall ^
    -ladvapi32 -lshell32 -lole32 -luser32 || goto fail

del /q setup_res.o
del /q app_res.o
echo BUILD OK: ScreenReplayer.exe / uninstall.exe / ScreenReplayer_Setup.exe
exit /b 0

:fail
echo BUILD FAILED
exit /b 1