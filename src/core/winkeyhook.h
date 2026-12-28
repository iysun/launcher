#pragma once
#include <QVector>
#include <functional>

// Windows 全局低级键盘钩子：复刻 niri 的 Win+Space/T/Q/F/H/L/J/K 等键位。
// Win+字母/空格已被系统注册（RegisterHotKey 返回 1409），必须用 WH_KEYBOARD_LL。
class WinKeyHook {
public:
    explicit WinKeyHook(std::function<void()> toggleLauncher = {},
                        std::function<void(bool, bool)> workspaceAction = {},
                        std::function<void()> windowListAction = {});
    ~WinKeyHook();
    WinKeyHook(const WinKeyHook &) = delete;
    WinKeyHook &operator=(const WinKeyHook &) = delete;
};

// 供 Ctrl+Space 切布局时注入 Win+Space 使用：这段注入应透传给系统切布局，而不是触发 launcher
void winKeyHookSetPassThroughWinSpace(bool pass);

// 当前工作区可见窗口，按任务栏图标从左到右顺序；供工作区切换器弹窗列窗口用
QVector<quintptr> winKeyHookTaskbarWindowOrder();
