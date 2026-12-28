#pragma once

// Windows 全局低级键盘钩子：复刻 niri 的 Win+F/T/Q/H/J/K/L 窗口操作。
// Win+字母已被系统注册（RegisterHotKey 返回 1409），必须用 WH_KEYBOARD_LL。
class WinKeyHook {
public:
    WinKeyHook();
    ~WinKeyHook();
    WinKeyHook(const WinKeyHook &) = delete;
    WinKeyHook &operator=(const WinKeyHook &) = delete;
};
