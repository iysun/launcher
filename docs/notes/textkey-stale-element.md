# OnTextKey 里不能用上一帧的 Element

**现象**：搜索框里按 `Ctrl+A` / `Ctrl+E` / `Ctrl+F` / `Ctrl+B` / `Ctrl+D` / `Ctrl+K`，或 `Alt+F` / `Alt+B` / `Alt+D`，launcher 进程直接消失。Windows 应用程序日志里没有对应的崩溃记录。

**原因**：`OnTextKey` 在两帧之间调用。回调里如果再用上一帧建造时拿到的 `ui.Element`（`SetTextSelection`、`ReplaceText`），mygo 默认会 panic：`ui: element from pass N used in pass M`。带 `-H windowsgui` 的程序没有控制台，这段栈被丢掉，看起来就像闪退。

**做法**：按键回调只记下要做的编辑。下一帧建造搜索框时，用这一帧的 `Element` 再移动光标或改文字。`Alt+F` / `Alt+B` / `Alt+D` 在 Windows 上到不了 `OnTextKey`（被当成可能出字符的键），改由窗口快捷键收下，同样留到这一帧再改。没有控制台时，把 `stderr` 接到 `%APPDATA%\launcher\crash.log`，下次 panic 能留下栈。
