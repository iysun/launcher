# Windows 复刻 niri 的 Win+F/T/Q/H/J/K/L

**现象**：想和 niri + DMS 的 `Mod`（Win）键位一致：`Win+T` 开终端、`Win+Q` 关窗口、`Win+F` 最大化、`Win+H/J/K/L` 左/下/上/右聚焦窗口。

**原因**：

- Windows 把几乎所有 `Win+字母` 注册成了系统热键（`RegisterHotKey` 全部返回 1409），`QHotkey` 无法注册这些组合，必须用 `WH_KEYBOARD_LL` 低级钩子并吞掉对应事件。
- 吞掉按键后系统会认为只按了 Win，松开 Win 时会弹开始菜单；需要在触发时注入一次未分配虚拟键 `VK 0xE8`（menu mask key），让系统认为发生过组合键。
- `Win+L` 是系统底层保留的锁屏键，低级钩子也拦不住；必须设 `HKCU\Software\Microsoft\Windows\CurrentVersion\Policies\System\DisableLockWorkstation=1` 后才能用 L 做“聚焦右侧”。该策略也会让 `LockWorkStation()` 失效，所以 `Win+Alt+L` 锁屏时临时放开策略、锁完恢复。

**正确做法**：`src/core/winkeyhook.cpp` 安装低级钩子，映射 `Win+T/Q/F/H/J/K/L` 到窗口操作；`Win+T` 优先启动 `wezterm-gui.exe`（回退 `wezterm start` / `wt` / `pwsh`）。`Win+H/J/K/L` 对普通窗口按中心点方向选同显示器上最近的可见顶层窗口；当前窗口全屏/最大化时没有方位关系，改按稳定的窗口顺序循环（`H/K` 上一个、`J/L` 下一个，聚焦不改变顺序），否则全是全屏窗口时按坐标选会一直选错或没有候选。
