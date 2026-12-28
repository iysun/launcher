# 功能规划（索引）

「已完成」直接列在下方；「待实现」每项独立成文，本节只是**索引**，按需点开。

## 已完成

| 功能 | 说明 |
|------|------|
| 全局热键唤起 | `Alt+Space` 显示/隐藏窗口 |
| 输入法布局切换（Windows） | 全局热键 `Ctrl+Space` 在系统英文键盘布局与中文输入法之间切换（等价 `Win+Space`）；主热键占用 `Ctrl+Space` 时不注册，让位主热键 |
| 窗口操作（Windows） | 低级键盘钩子（Win+字母/空格被系统占用，RegisterHotKey 注册不到）：`Win+Space` 唤起/隐藏 launcher、`Win+T` 打开内置终端 `lterm`（独立 exe/进程，libghostty-vt + ConPTY，支持 Kitty 图像/PNG 渲染；找不到 lterm 才回退 WezTerm）、`Win+Q` 关闭前台窗口、`Win+F` 最大化/还原前台窗口、`Win+H/L` 按任务栏图标从左到右切换窗口（左=上一个、右=下一个，按住连续切换，松键后弹出窗口图标列表）；`Win+J/K` 切换工作区（J=下一个/末尾新建，K=上一个）、`Win+Shift+J/K` 移动当前窗口到下一个/上一个工作区并跟随；切换/移动/切窗口时屏幕中央短暂弹出 GNOME Alt+Tab 风格的纯图标窗口切换列表（按任务栏图标顺序列出当前工作区的窗口，只显示图标，当前窗口高亮；空工作区显示“无窗口”；按住连续操作期间不弹，松键后才显示）、`Win+Shift+H/L` 左/右移动当前窗口的任务栏图标（按住可连续移动，图标跟手移动）、`Win+Alt+L` 锁屏；启动时设 `DisableLockWorkstation=1` 让 `Win+L` 可用于切换窗口 |
| 任务栏顺序（Windows） | 以系统任务栏图标位置为准：Never combine 时直接按 `Window: 0x...` 对应窗口；合并模式按 `Appid:` 归组、同组窗口保持相对顺序；`Win+H/L`、`Win+Shift+H/L` 共用这份顺序 |
| 内置终端 lterm（Windows） | `src/terminal/` 独立构建为 `lterm.exe`（独立进程，不依赖 launcher 常驻）；基于 `third_party/libghostty-vt`（libghostty-vt 1.0.0）解析 VT/颜色/光标/回滚，Qt Widgets 绘制等宽字体网格；ConPTY 启动 pwsh/powershell/cmd（可用 `lterm.exe -e <program> [args...]` 指定）；支持 Kitty graphics 图片渲染（PNG 用 Qt 解码，渲染层按 z-index 绘制）、自绘无边框标题栏（拖拽/双击最大化/最小化/最大化-还原/关闭，边缘可缩放）、选区复制/粘贴、滚轮/Shift+PageUp/PageDown 滚动回滚、窗口缩放重排和终端标题同步；随 exe 分发 Microsoft ConPTY 1.25 以透传 APC 图像序列 |
| 无边框悬浮窗 | 居中显示，失焦自动隐藏，always-on-top |
| 键盘导航 | ↑ ↓ 移动焦点，Enter 执行，Esc 关闭；Emacs 键位：`C-n`/`C-p` 上下选项（焦点留搜索框）、`C-g` 取消、`C-a`/`C-e` 行首尾、`C-f`/`C-b` 左右移、`C-d` 删后字符、`C-k` 删到行尾、`M-f`/`M-b` 按词左右移、`M-d` 删后一词 |
| 应用搜索插件 | Windows 扫描 Start Menu `.lnk`，Linux 解析 `.desktop`；`QFileSystemWatcher` 监听扫描目录，装/卸应用后去抖重扫，免重启刷新 |
| 结果项展示 | 自定义 delegate：真实应用图标 + 两行（标题 / 真实路径，长路径中间省略）。Windows 用 COM 解析 `.lnk` 目标 exe |
| 搜索排序与高亮 | 按匹配质量排序（完全相等 > 前缀 > 词首 > 子串 > 子序列模糊，同档优先短标题）；支持子序列模糊匹配（如 `ff`→Firefox）；命中字符高亮（连续与非连续均支持）；默认选中首项；搜索框与列表拼为一体卡片 |
| frecency 排序 | 记录使用频率与最近使用时间（持久化到用户数据目录 `usage.json`），常用项在同档匹配内上浮；加分有界（≤60），不跨匹配档 |
| 插件接口 | `IPlugin` 抽象接口，支持任意扩展（`triggerPrefix` 前缀路由、`executeAlt` 次级动作均为可选）；输入命中某前缀插件时自动抑制全局插件，避免应用结果污染命令/文件视图 |
| 次级操作 | `Ctrl+Enter` 触发结果的次级动作；应用插件用于把路径/命令复制到剪贴板（不计入 frecency） |
| 命令插件 | `/` 前缀触发 launcher 自身命令：`help`（自定义帮助页，分快捷键/前缀/命令三区）、`settings`（打开设置）、退出、重载应用列表、打开数据目录、重启；裸 `/` 列出全部命令（命令面板式），可按中文标题或英文 id 过滤；通用命令注册表（动作用 `std::function`，由 `main.cpp` 装配，插件不耦合具体能力） |
| 文件搜索插件 | `@` 前缀触发，递归扫描用户目录（桌面/文档/下载/图片）做文件名模糊匹配；回车用默认程序打开，`Ctrl+Enter` 打开所在目录；**异步查询**（`QtConcurrent` 工作线程遍历 + 失效代次丢弃过期结果，不阻塞 UI），带访问数上限兜底，图标在主线程对展示项补齐 |
| 网页搜索插件 | `?` 前缀触发，每个搜索引擎作为一条结果（Google / Bing / Baidu / GitHub）；回车默认浏览器打开；frecency 按引擎聚合，用多哪个自动排前 |
| 系统托盘 | 启动后常驻托盘放大镜图标（QPainter 绘制，Catppuccin blue）；双击托盘图标等同全局热键（toggle 显示/隐藏）；右键菜单：显示/隐藏、退出 |
| 设置界面 | `/settings` 命令打开；Catppuccin 风格自定义对话框（可拖拽标题栏，Esc 关闭）；三项配置持久化到 `settings.json`：① 全局热键（`HotkeyEdit` 低级钩子录制，支持 Alt+Space 等系统保留键）；② 开机自启动（Windows 写入 `HKCU\...\Run`，登录启动时不弹出搜索框，只留托盘，等热键再唤起）；③ 插件启用/禁用 |

## 待实现

（暂无）

> 实现某项后：把它从「待实现」移到「已完成」表，并相应处理 `features/` 下的文件。新增功能需求则加一篇 + 补一行索引。
