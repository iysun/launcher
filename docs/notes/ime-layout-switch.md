# Windows 下用 Ctrl+Space 切换系统输入布局

**现象**：希望 `Ctrl+Space` 像 Linux fcitx5 一样，在系统英文键盘布局与中文输入法（小狼毫等）之间切换，效果等价 `Win+Space`。

**原因**：Windows 的 `Win+Space` 是系统固定热键，原生 `Ctrl+Space` 只作用于当前 IME（开关/内部英文），切不到英文键盘布局。

**正确做法**：用 `QHotkey` 注册 `Ctrl+Space`，回调中 `SendInput` 注入 `Win+Space`。触发时物理 Ctrl 仍按着，注入前必须先发一次 `VK_LCONTROL` keyup，否则实际按下的组合会变成 `Ctrl+Win+Space`。仅 Windows 注册；主热键也配置为 `Ctrl+Space` 时让位主热键，不注册此热键。

**与 Win+Space 唤起 launcher 的冲突**：`src/core/winkeyhook.cpp` 的低级钩子把真实 `Win+Space` 吞掉作为 launcher 开关，所以 `Ctrl+Space` 注入的 `Win+Space` 在注入前后要调用 `winKeyHookSetPassThroughWinSpace(true/false)`，让钩子放行这段注入给系统切键盘布局，否则 `Ctrl+Space` 会变成唤起 launcher。
