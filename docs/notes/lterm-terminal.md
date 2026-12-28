# 内置终端 lterm（libghostty-vt + ConPTY）

**结构**：`lterm.exe` 是 launcher 工程里的独立可执行文件/独立进程，不依赖 launcher 常驻。`Win+T` 优先启动 launcher.exe 同目录的 `lterm.exe`，找不到才回退到 WezTerm / Windows Terminal / PowerShell。源码在 `src/terminal/`。

**终端核心**：VT 解析、屏幕/回滚、样式、光标、Kitty graphics 存储和布局全部用 `third_party/libghostty-vt`（libghostty-vt 1.0.0，官方 Windows x64 DLL + 导入库 + 头文件，MIT）。Qt Widgets 只负责字体、绘制、键鼠和窗口；PTY 用 Windows ConPTY。

**窗口与标题栏**：`TerminalWindow` 用 `Qt::FramelessWindowHint` 去掉系统标题栏，顶部自绘标题栏（参考 ELYTerminal：背景与终端一致 `#1e1e2e`、无图标、无底部分割线，左侧 16px 处低对比 `#a6adc8` 标题、右侧细线最小化/最大化-还原/关闭按钮）；ConPTY/PowerShell 默认标题形如 `Administrator: C:\...\pwsh.exe`，显示前清洗成 `pwsh`（程序自己设置的标题原样展示）；左键拖拽走 `QWindow::startSystemMove()`（支持系统贴靠，最大化时先还原并保持鼠标比例），双击切换最大化，标题跟随终端 OSC 标题；Windows 下补 `WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU`、在 `nativeEvent` 的 `WM_NCHITTEST` 返回边缘缩放命中区，并向 `GWL_EXSTYLE` 补 `WS_EX_APPWINDOW`（否则 frameless 窗口没有任务栏按钮），同时用 QPainter 绘制 `>_` 终端图标并通过 `QApplication::setWindowIcon` 设为应用/窗口图标（否则任务栏只有空白默认图标）。`WM_NCCALCSIZE` 返回 0 让客户区铺满整个窗口，并拦截 `WM_NCPAINT`/`WM_NCACTIVATE` 阻止默认过程再画非客户区边框，再配合 `DwmSetWindowAttribute` 设深色模式 / 圆角 / 深色边框，彻底去掉顶部残留的浅色边框（只保留 2px 深色外框）。

**关键坑**：

- **系统 conhost 会吞掉 Kitty graphics 等 APC 序列**。用系统 `CreatePseudoConsole` 时子进程写出的 `ESC _ G ... ESC \` 到不了终端；必须加载随 exe 分发的 Microsoft ConPTY 1.25（`third_party/conpty/x86_64` 的 `conpty.dll` + `OpenConsole.exe`）。`src/terminal/ptyprocess.cpp` 在启动时从 exe 同目录 `LoadLibraryW("conpty.dll")` 并取 `CreatePseudoConsole` / `ResizePseudoConsole` / `ClosePseudoConsole`，拿不到才回退系统 kernel32 版本。
- **libghostty-vt 不自带 PNG 解码**。必须在创建 terminal 前 `ghostty_sys_set(GHOSTTY_SYS_OPT_DECODE_PNG, ...)` 注册解码回调；否则 `a=T,f=100` 的 PNG 图像会被库直接拒绝。`terminalwidget.cpp` 用 Qt 的 `QImage::fromData` 解码后按 8-bit RGBA 打包，用 `ghostty_alloc` 分配交给库。
- **图像渲染**：每帧从 render state 取 `GHOSTTY_RENDER_STATE_DATA_IMAGE_ITERATOR` 得到 placement，按 layer / z-index 在背景、文字之间分层绘制；像素从 `GHOSTTY_TERMINAL_DATA_KITTY_GRAPHICS` + `ghostty_kitty_graphics_image()` 取已解码 RGBA/RGB/GRAY 数据，按 `(imageId, generation)` 缓存成 `QImage`。支持 PNG（`f=100`）以及直接 RGB/RGBA 像素上传。
- **刷新与输入**：ConPTY 输出在后台线程 `ReadFile`，通过 queued signal 回主线程写 `ghostty_terminal_vt_write`；键盘用 `ghostty_key_encoder_encode` 按终端的 Kitty keyboard / 光标应用模式等状态编码，左键拖拽选区、Ctrl+Shift+C/V 复制粘贴（formatter + paste_encode），滚轮/Shift+PageUp/PageDown 滚动回滚。
- **图标资源**：应用/任务栏图标 `lterm-{16..256}.png` 和标题栏按钮 `win-{minimize,maximize,restore,close,close-hover}.png` 都放在 `resources/icons/`，由 `resources/terminal.qrc` 编进 Qt 资源，代码里只用 `QIcon` / `QPixmap` 加载，不再用 QPainter 画图标。

**运行环境**：Windows 10 1809+（需要 ConPTY API）；构建时 `lterm.exe` 旁边需要 `ghostty-vt.dll`、`conpty.dll`、`OpenConsole.exe`、`OpenConsoleProxy.dll` 和 Qt DLL，CMake POST_BUILD 会复制前四个（Qt DLL 由 `windeployqt` 或现有 build 目录提供）。
