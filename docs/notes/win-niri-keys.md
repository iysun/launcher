# Windows 复刻 niri 的 Win+F/T/Q/H/J/K/L

**现象**：想和 niri + DMS 的 `Mod`（Win）键位一致：`Win+Space` 开 launcher、`Win+T` 开终端、`Win+Q` 关窗口、`Win+F` 最大化、`Win+H/L` 按任务栏图标顺序切窗口、`Win+J/K` 切工作区、`Win+Shift+H/L` 移动窗口在任务栏的位置。

**原因**：

- Windows 把几乎所有 `Win+字母` 注册成了系统热键（`RegisterHotKey` 全部返回 1409），`QHotkey` 无法注册这些组合，必须用 `WH_KEYBOARD_LL` 低级钩子并吞掉对应事件。
- 吞掉按键后系统会认为只按了 Win，松开 Win 时会弹开始菜单；需要在触发时注入一次未分配虚拟键 `VK 0xE8`（menu mask key），让系统认为发生过组合键。
- `Win+L` 是系统底层保留的锁屏键，低级钩子也拦不住；必须设 `HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\System\DisableLockWorkstation=1` 后才能用 L 做“聚焦右侧”。该策略也会让 `LockWorkStation()` 失效，所以 `Win+Alt+L` 锁屏时临时放开策略、锁完恢复。

**正确做法**：`src/core/winkeyhook.cpp` 安装低级钩子，映射 `Win+Space/T/Q/F/H/L/J/K` 到对应动作；`Win+T` 优先启动 launcher.exe 同目录的内置终端 `lterm.exe`（独立 exe/进程；找不到再回退 `wezterm-gui.exe` / `wezterm start` / `wt` / `pwsh`，见 [lterm-terminal.md](lterm-terminal.md)）；`Win+Space` 经回调调用 `MainWindow::toggle()`（不再被系统输入法切换吃掉）。

`Win+H/L` 以任务栏图标位置为准：用 UI Automation 读取 `Shell_TrayWnd` 下 `Appid:` 任务栏按钮的横坐标，窗口按对应 Appid 的横坐标稳定排序（同 Appid 的窗口保持相对顺序），`H` 取上一个、`L` 取下一个，不再按窗口屏幕坐标判断（全屏窗口全重叠时坐标法会失效）。

`Win+J/K` 切换 Windows 虚拟桌面：读注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops` 和未公开的 `IVirtualDesktopManagerInternal`（explorer 的 ImmersiveShell，Windows 11 接口 IID `{53F5CA0B-158F-4124-900C-057158060B27}`），用其 `SwitchDesktop` 切桌面；`J` 在最后一个桌面时用 `Win+Ctrl+D` 新建一个，模拟 niri 的动态工作区。`Win+Shift+J/K` 移动当前窗口到下一个/上一个工作区并跟随：公开的 `IVirtualDesktopManager::MoveWindowToDesktop` 对跨进程窗口会返回 `E_ACCESSDENIED`，所以改用 `IVirtualDesktopManagerInternal::MoveViewToDesktop`（经 `IApplicationViewCollection::GetViewForHwnd` 拿 IApplicationView）；参照 Ciantic/VirtualDesktopAccessor / SpikePy/Windows-Virtual-Desktop-Shortcuts。每次 `Win+H/L`、`Win+Shift+H/L`、`Win+J/K`、`Win+Shift+J/K` 在松开按键后短暂弹出 GNOME Alt+Tab 风格的窗口切换列表（`src/ui/workspaceswitcher.cpp`：横向圆角深色面板，按任务栏顺序列出当前/目标工作区窗口，只显示图标、不显示标题，当前窗口蓝色描边高亮；空工作区显示“无窗口”），不覆盖任务栏、不抢焦点；按住连续操作期间不弹，避免 UIA 查询和弹窗刷新打断连续切换/移动。`Win+Shift+H/L` 继续移动任务栏图标。未公开 COM 接口随 Windows 大版本更新可能失效。

`Win+Shift+H/L` 调整任务栏图标位置：找到当前窗口对应的任务栏按钮，`IUIAutomationElement::SetFocus()` 聚焦它，然后用 `SendInput` 发系统原生的 `Alt+Shift+←/→` 让 Explorer 移动图标，最后把焦点还给原窗口。按住 H/L 时低级钩子直接在每个按键重复事件里推进下一步（140ms 节流，不依赖 Qt 定时器，也不等事件循环）；每一步 `moveTaskbarIconStep` 短暂 SetFocus 任务栏按钮 → 发 Alt+Shift+方向 → 立即把前台焦点还给原窗口，保证当前窗口基本保持激活；松键后 `stopMoveRepeat` 等图标落定再还焦点并弹出窗口列表。`Win+H/L` 按住同理：`startFocusRepeat` 开始时抓一次任务栏顺序存本地列表，之后按 140ms 节流直接激活下一个窗口，松键后弹窗。只映射 H/L（左/右）；J/K 不映射，因为任务栏图标只有水平位置。窗口到任务栏 Appid 的映射：先读窗口 `PKEY_AppUserModel_ID`，再按 exe 完整路径匹配（如 ELYTerminal），最后按 exe 名词元模糊匹配（如 WezTerm/Emacs/DingTalk）。分组图标移动时同组窗口一起移动。
