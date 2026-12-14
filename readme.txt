ScreenReplayer —— 屏幕滚动回看器

一、文件说明
ScreenReplayer.c            主程序源码
uninstall.c                 卸载程序源码
setup.c / setup.rc          安装程序源码与资源脚本(内嵌 exe)
app.rc                      图标资源脚本(1=程序图标 2=托盘图标 3=暂停态托盘图标)
app.ico                     程序 / 安装包图标
tray.ico                    托盘图标(记录中)
tray_gray.ico               托盘图标(已暂停, 灰度压暗)
make_icons.ps1              由 PNG 打包多尺寸 ICO 的工具脚本
build.bat                   一键编译全部程序
ScreenReplayer_Setup.exe    安装包成体(单文件, 已内嵌主程序与卸载程序)

注: 目录内只保留源码、图标资源与安装包本体。
ScreenReplayer.exe / uninstall.exe 属于编译产物, 需要时双击 build.bat 现场生成;
ScreenReplayer.ini 为运行时配置, 首次运行后自动创建。

二、编译
双击 build.bat, 需要 MinGW-w64 的 gcc 与 windres 在 PATH 中。
输出: ScreenReplayer.exe / uninstall.exe / ScreenReplayer_Setup.exe

三、主程序功能
1. 托盘常驻, 后台按“存储帧率”(1-10fps) 截屏, JPEG 压缩后环形存储最近 N 分钟。
   存储时长不设上限, 由“应用设置”时的容量审计决定可用范围。
2. 存储介质可选:
   - 内存存储: 压缩帧全部驻留内存。
   - 硬盘存储: 压缩帧写入 %LOCALAPPDATA%\ScreenReplayer\cache\*.jpg,
     并维护追加式索引 index.dat。
     · 关闭程序或重启电脑后, 之前的影像不会丢失, 下次启动自动接续。
     · 新旧两次会话之间会自动插入 3 秒黑屏帧, 作为分界标记。
     · 关机/重启的时长不会被算进回放时间轴: 历史帧按“帧间真实间隔”拼接,
       最新一帧直接落在 3 秒黑场之前, 索引里存的也是压缩后的时间,
       因此多次重启也不会重新摊开空洞。
     · 运行中被睡眠/休眠打断时, 同样把空档压成 3 秒黑场(靠全局时间轴偏移),
       并整体重写索引, 避免回放卡在关机最后一屏上僵住。
     · 切回“内存存储”并应用时, 磁盘缓存会被清空。
3. 容量审计: 点击“应用设置”时按当前参数估算占用
   - 内存存储: 预估占用必须低于物理内存的 60%
   - 硬盘存储: 预估占用必须低于 C 盘剩余空间的 40%
   估算方式 = 单帧平均字节 × (存储时长 × 60 × 存储帧率);
   若尚无帧, 现场截屏编码一帧取大小。超限弹窗报错并拒绝应用。
4. 托盘交互:
   - 单击托盘图标: 暂停 / 继续记录(暂停时图标变为灰度暗色)
   - 双击托盘图标: 打开设置
   - 右键菜单: 设置 / 立即回看 / 暂停记录(不再提供退出)
5. 设置窗口(标题 XDHScreenReplayer-setting):
   存储时长(分钟)、存储帧率(1-10 fps)、存储位置(内存/硬盘)、回看快捷键,
   “应用设置”按钮在右下角, 页面不再有底部提示栏。
6. 回看窗口(标题 ScreenReplayer):
   - 播放/暂停、进度条拖动、逐帧(← →)、空格切换播放。
   - 倍速 0.25x / 0.5x / 1.0x / 2.0x / 4.0x / 6.0x / 8.0x, 高倍速按时间定位帧,
     自动跳帧播放。
   - 导出视频: 调用系统 Media Foundation 的 H.264 编码器, 直接导出 MP4,
     不依赖 ffmpeg。导出时按行翻转写入, 画面方向与屏幕一致。
   - 底栏浅灰配色; 画面采用常驻双缓冲 + 只刷新画面区, 刷屏不闪烁。
   - 画面左下角状态文字带半透明底衬, 任意背景下均可读。

四、安装 / 卸载
运行 ScreenReplayer_Setup.exe:
1) 弹窗“制作人声明”: 本软件由 @徐小小的电子制作 制作
2) 弹窗“软件介绍”: 使用滚动方式对屏幕内容进行记录 (确认/取消, 取消即退出安装)
3) 释放 ScreenReplayer.exe 与 uninstall.exe 到 C:\Program Files\ScreenReplayer
   (无写权限时退回到 C:\ScreenReplayer)
4) 写入自启动项 HKCU\Software\Microsoft\Windows\CurrentVersion\Run\ScreenReplayer
5) 写入卸载项 HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\ScreenReplayer
6) 弹窗“提示”: 安装成功, 并立即运行 ScreenReplayer.exe

卸载: 运行安装目录下的 uninstall.exe, 或系统“应用和功能”中的 ScreenReplayer。