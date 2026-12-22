# CmdTray — 通用命令行托盘启动器

使用 C（C11）和 Win32 API 编写的 Windows 系统托盘小工具：通过 `cmd.exe` 执行任意本机命令，可启动或停止服务程序、脚本、命令行工具。程序只有一个 EXE，不依赖 .NET、Electron 或额外的运行库 DLL。

![启动命令编辑窗口](docs/editor-preview.png)

> 本文中的“命令窗口 / 命令行窗口”指运行中的命令所对应的控制台窗口；左键单击打开的“启动命令编辑窗口”与它相互独立。

## 功能

| 操作 | 行为 |
| --- | --- |
| 启动程序 | 只在系统托盘出现图标，不创建可见主窗口或控制台窗口；同一文件夹重复启动会弹出该实例的编辑窗口 |
| 多实例 | 同一文件夹只允许一个实例；放在不同文件夹的副本可以同时运行，各自拥有独立的 `settings.ini`、托盘图标、菜单、进程树和命令窗口 |
| 左键单击托盘图标 | 弹出“编辑启动命令”窗口；`Enter` 保存，`Esc` 取消，关闭窗口不会退出程序 |
| 右键 → 启动 | 通过 `cmd.exe /d /s /c` 执行保存的命令；控制台窗口默认隐藏，启动后不会在任务栏留下终端按钮 |
| 右键 → 停止 | 终止本次启动创建的整棵进程树，包括已经转到后台的子进程 |
| 右键 → 显示 / 隐藏 | 未运行时该项为灰色“显示”；运行且命令窗口隐藏时为“显示”，点击后显示控制台窗口、菜单变为“隐藏”；再次点击隐藏控制台窗口、菜单变回“显示”。只切换可见性，不影响进程 |
| 右键 → 退出 | 停止正在运行的进程树、移除托盘图标并退出 |

状态反馈：

- 停止时托盘图标为蓝灰色终端图标，运行中变为带绿色指示点的图标；鼠标悬停显示状态和已配置命令的可执行文件名（仅文件名，不含路径和参数）。
- 右键菜单始终包含“启动”“停止”“显示/隐藏”“退出”；停止时“停止”和“显示”均为灰色不可选；运行时“显示/隐藏”按命令窗口是否可见动态显示“显示”或“隐藏”。
- 命令窗口显示后会像普通控制台一样出现在任务栏；再次点击“隐藏”后任务栏按钮随之消失。左键单击仍可随时打开命令编辑窗口，不受“显示/隐藏”状态影响。
- 命令自然结束、启动失败、停止成功等情况会通过托盘气泡提示；非零退出码也会显示。
- 编辑窗口中保存命令会写入 EXE 同目录的 `settings.ini`（带 BOM 的 UTF-8），下次启动自动恢复。
- 只有点击“保存”后才算已配置：首次运行尚未保存 `settings.ini` 时，悬停提示不显示命令行（启动仍可使用默认的 `cmd.exe`）；保存后立即显示可执行文件名。
- 悬停提示使用 Windows 通知区域的标准工具提示，文本以 `CRLF` 分行。包括气泡通知在内的每次更新都会保留 `NIF_SHOWTIP`，状态变化或通知消失后悬停提示仍然有效。

## 使用方法

1. 构建后运行生成的 `dist\CmdTray.exe`（见[编译](#编译)）。Windows 11 可能把新图标放在任务栏的“隐藏的图标”溢出面板里，可以把它拖到任务栏上常驻。
2. **左键单击**托盘图标，可以修改启动命令并保存。
3. **右键单击**托盘图标，选择“启动”。控制台窗口默认隐藏；需要查看输出或交互时选择“显示”，菜单随即变为“隐藏”，再次点击即可隐藏命令窗口。需要结束进程时选择“停止”，需要结束工具时选择“退出”。

把编译生成的 `CmdTray.exe` 复制到不同文件夹即可同时运行多个实例；每个文件夹各自读取本目录下的 `settings.ini`，互不影响。同一文件夹再次运行同一个 EXE 时，只会弹出该文件夹实例的编辑窗口。

## 复制到其他文件夹与完整性提示

通知区域（系统托盘）图标要求 CmdTray 进程至少为 **Medium（普通）完整性**。如果所在目录带 Low 低完整性标签，从其中复制出的 EXE 会继承 Low：Windows 可能把它当作不受信任的程序并显示“Windows 已保护你的电脑”；即使继续运行，低完整性进程也无法向资源管理器注册通知图标，表现为“进程在，但托盘没有图标”。这不是缺少某个 DLL，也不是程序不能在普通目录中运行。

- 推荐使用随附的 [copy-cmd-tray.cmd](copy-cmd-tray.cmd) 把程序复制到独立目录。在项目根目录打开普通命令提示符，执行（目标路径换成实际位置）：

```cmd
copy-cmd-tray.cmd "C:\Tools\CmdTray"
```

  脚本优先复制自己旁边的 `CmdTray.exe`，否则复制项目中的 `dist\CmdTray.exe`；因此根目录脚本和构建后生成的 `dist\copy-cmd-tray.cmd` 都可直接使用。目标目录不存在时会自动创建，随后为当前用户补上该副本的控制权限，并显式把它标为 Medium。成功后输出 `Copied to "...\CmdTray.exe" with Medium integrity.`。部署到其他机器只需要 EXE，不需要复制脚本、源码或文档。

- 从某些窗口或文档复制路径时，路径首尾可能夹带不可见的双向控制字符或零宽字符（例如 `U+202A`）。脚本会自动清除 `U+200B–U+200F`、`U+202A–U+202E`、`U+2060`、`U+2066–U+2069`、`U+FEFF`，并忽略两端的空白和引号，所以无需手工删除这些字符。
- 脚本会创建目标目录并写入文件，因此需要目标位置的写权限。`Program Files` 等受保护目录在普通权限下可能拒绝写入，脚本会明确提示 `Access denied...`。此时请改用当前用户可写的目录，或在确实需要该位置时从“以管理员身份运行”的命令提示符执行。目标文件夹自身若仍是 Low 标签，以后直接复制到其中的文件仍会继承 Low；请每次通过脚本复制，或先把该文件夹标为 Medium（例如使用管理员命令提示符执行 `icacls "<目标目录>" /setintegritylevel "(OI)(CI)M" /T /C`）。
- 如果手工复制的副本已经被标成了 Low，可在普通命令提示符中修复它（把路径替换为实际路径）：

```cmd
icacls "C:\Tools\CmdTray\CmdTray.exe" /setintegritylevel Medium
```

  若提示拒绝访问，用 [copy-cmd-tray.cmd](copy-cmd-tray.cmd) 重新复制，或先执行 `icacls "<路径>\CmdTray.exe" /grant "%USERNAME%:(F)"`。
- 程序在低完整性下启动时会弹出“CmdTray 无法显示托盘图标”的说明框，并以退出码 1 退出，不会静默驻留后台。可用 `icacls "<路径>\CmdTray.exe"` 检查：应看到 `Mandatory Label\Medium Mandatory Level`，而不是 `Low Mandatory Level`。
- “Windows 已保护你的电脑”也可能来自 Microsoft Defender SmartScreen 对无签名或低信誉程序的提示。本项目不附带受信任的代码签名；从源码构建或自行复制的程序同样没有签名，因此即使完整性为 Medium，通过网络分发后在陌生电脑上仍可能看到此提示。面向外部发布时，应使用受信任的代码签名证书并维护可信的发布渠道，不要为此关闭系统安全功能。普通目录中的 Medium 副本可避免因 Low 标签导致的托盘注册失败，但不会消除签名或信誉提示。

首次运行、尚未保存配置时，编辑框中的默认启动命令是：

```cmd
cmd.exe
```

直接启动它会在隐藏的控制台中打开一个交互式命令提示符：右键选择“显示”即可看到并输入命令；在窗口中输入 `exit` 或选择“停止”即可结束，托盘会回到“已停止”状态。

已保存配置后，鼠标悬停在托盘图标上会多出一行“命令：可执行文件名”，只显示可执行文件本身，不显示所在目录和参数。例如：

| 已保存的启动命令 | 悬停提示显示的命令名 |
| --- | --- |
| `"C:\Tools\my-tool.exe" --watch "C:\Data\input"` | `my-tool.exe` |
| `cd /d "C:\Servers\MyServer" && server.exe --config server.toml` | `server.exe` |
| `python -m http.server 8080` | `python` |
| `cmd.exe /d /c echo done` | `cmd.exe` |

提示规则：

- 未保存 `settings.ini` 时不显示“命令：”这一行；只保存默认的 `cmd.exe` 后才会显示 `cmd.exe`。
- 以第一个非内建命令段的首个程序名为准：`cd ... && program.exe`、`@echo off & program.exe` 等前置内建命令段会被跳过；支持带空格的引号路径及正斜杠、反斜杠路径。
- 命令只包含内建命令，或使用 `start`、`call`、`if` 等复杂内建命令段而无法静态识别可执行文件时，省略该行。

如果要启动自己的程序，可在编辑窗口中替换为任意命令，例如：

```cmd
python.exe app.py --port 8080
```

```cmd
cd /d "C:\Servers\MyServer" && server.exe --config server.toml
```

```cmd
"C:\Tools\my-tool.exe" --watch "C:\Data\input"
```

注意：

- 命令的工作目录是 **EXE 所在目录**；使用相对路径时请先 `cd /d`，或者直接写绝对路径。
- 不必在命令里再写 `cmd /c`，工具会自动用 `cmd.exe /d /s /c` 执行。
- 建议直接写目标程序，不要用 `start` 前缀。`start` 可能另开终端窗口，而且本工具只管理自己创建的 Job Object 中的进程。
- 不同文件夹的副本彼此独立：停止或退出一个实例不会影响其他实例；同一文件夹的副本共享单实例互斥体。
- “显示/隐藏”只控制本工具启动 `cmd.exe` 时创建的那个控制台窗口；命令自己通过 `start` 等方式另外打开的窗口不受它控制。
- 如果通过 Windows 服务、计划任务、WMI 等外部机制另行启动进程，那些进程不会属于本工具的作业，不能被“停止”结束。
- 配置保存在 EXE 旁边，因此请把程序放在当前用户可写的目录；放到 `Program Files` 等受保护目录时保存配置会失败并提示。
- 同一份 `settings.ini` 也可手动编辑，格式为一行 `command=启动命令`；保存时使用带 BOM 的 UTF-8。

## 编译

环境：Windows 10/11 x64、MinGW-w64 工具链（`x86_64-w64-mingw32-gcc` 与 `windres`）、Windows PowerShell 5.1 或更高版本。把工具链的 `bin` 目录加入 `PATH`，或者把环境变量 `CMDTRAY_MINGW_BIN` 设为这个目录（优先使用）。

在资源管理器里双击 [build.cmd](build.cmd)，或在终端执行：

```powershell
.\build.cmd
```

也可以直接运行 PowerShell 脚本：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

构建脚本会：

1. 自动查找 `x86_64-w64-mingw32-gcc.exe` 和 `windres.exe`：若设置了 `CMDTRAY_MINGW_BIN`，直接从该目录查找；否则先查找 `PATH`，再检查常见 MinGW-w64 安装位置。
2. 用 `windres` 编译图标和清单资源，再以 `-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -municode -mwindows -static -s` 编译链接，产物是 `dist\CmdTray.exe`，并把 [copy-cmd-tray.cmd](copy-cmd-tray.cmd) 放到 `dist` 中。EXE 只依赖 Windows 自带的系统 DLL（`KERNEL32`、`USER32`、`GDI32`、`SHELL32`、`COMCTL32`、`ADVAPI32`、`msvcrt`）。
3. 把成品文件标为 **Medium（普通）完整性**。Windows 不允许 Low 完整性进程注册通知区域图标；某些受限工作区的目录标签是 Low，直接编译出来的 EXE 会继承它。脚本通过 `icacls` 给当前用户添加控制权限并设置 Medium 标签。若构建终端本身受限而无法设置，请在普通资源管理器或普通终端里重新运行 `build.cmd`。可用 `icacls dist\CmdTray.exe` 检查是否包含 `Mandatory Label\Medium Mandatory Level`。

部分 MinGW-w64 发行版（例如 Dev-C++ 自带的工具链）安装在带空格的路径下，其 `windres` 内置预处理器调用可能存在引号问题；脚本已显式指定 `--preprocessor=gcc.exe -E -xc -DRC_INVOKED` 并把工具链目录加入 `PATH`，以兼容这类发行版。

## 测试

两个测试都需要从普通（至少 Medium）完整性的 Windows 终端运行，在 Low 完整性沙箱里会打印 `SKIP` 并返回 2。需要 Python 3.10+；真实托盘测试还需要 Pillow（生成编辑窗口截图）。不需要 Python 也能直接使用或编译程序。

```powershell
python tests\smoke_test.py
```

[tests/smoke_test.py](tests/smoke_test.py) 在 `build\smoke test`（特意带空格）的独立副本上测试，不触碰 `dist\settings.ini`。覆盖：

- 启动后没有可见窗口；同一文件夹重复启动只唤醒已有实例的编辑窗口；
- 未保存配置时悬停提示不显示命令行；保存后提示只包含可执行文件名，表格化覆盖带引号路径、带空格路径、相对命令名、正反斜杠、`cd && program.exe`、`@echo off & program.exe`、带参数命令、只含内建命令等情况；
- 编辑器初始默认命令是 `cmd.exe`；左键回调显示编辑窗口，关闭时丢弃未保存内容；右键菜单的实际弹出窗口、四个操作项（包含动态“显示/隐藏”）、启用/禁用与默认项；
- 直接用默认 `cmd.exe` 启动隐藏的交互式命令提示符，验证控制台初始隐藏、显示与再次隐藏、菜单文字随之变化，停止后命令行进程和控制台窗口消失；
- 保存命令（UTF-8 BOM、去首尾空白、重启后从编辑器读回）；
- 启动三级进程树（`cmd → cmd → ping`），确认控制台窗口已创建且初始隐藏、没有可见终端；通过“显示”命令让控制台变为可见且菜单变为“隐藏”，再次触发后隐藏且菜单变回“显示”，期间进程持续运行；停止后所有 PID 和控制台窗口消失；
- 最初的 `cmd.exe` 提前退出、但 `start /b` 后台子进程仍在 Job 中的情况，托盘保持“运行中”，停止后后台进程全部消失；
- 退出码 0 和非零退出码都能恢复正常状态；
- 运行中（包括命令窗口可见时）“退出”终止进程树且返回 0；重启恢复 `settings.ini`。
- 不同文件夹的两个副本可同时运行：各自打开独立的编辑窗口、读取/保存各自的 `settings.ini`；同时启动时进程树互不混合，停止第一个不会影响第二个，退出第二个不会影响第一个。

真实托盘集成测试也在普通完整性级别下运行：

```powershell
python tests\tray_integration_test.py
```

[tests/tray_integration_test.py](tests/tray_integration_test.py) 会先验证 `dist\CmdTray.exe` 自身能以普通完整性启动，再检查编辑器中默认命令为 `cmd.exe`，然后把副本放进普通临时目录，调用真实的 `Shell_NotifyIcon` 做集成验证：图标注册与标准提示、气泡通知的 `NIF_SHOWTIP` 回归检查、`Shell_NotifyIconGetRect` 图标区域、真实右键弹出菜单、编辑/保存、提示中只显示 `ping.exe` 而不显示参数或地址、启动后控制台默认隐藏、实际控制台窗口的显示/隐藏切换、停止与退出。最后它会在两个不同临时文件夹各启动一个副本，确认真实通知区域能同时注册两个图标、各自的提示与配置独立，并能分别退出。它也会重新生成 `docs\editor-preview.png` 截图。Low 完整性环境下脚本会打印 `SKIP` 并返回 2（Windows 在该环境拒绝托盘注册）。测试需要在没有其他 CmdTray 实例运行时进行；回归检查验证的是通知参数，不能代替在真实托盘图标上人工悬停观察。

调试：给进程设置环境变量 `CMD_TRAY_DEBUG_LOG=<可写日志路径>` 后会输出带时间戳的窗口/进程/图标日志；未设置时完全不写日志文件。测试脚本使用这个可选开关。

## 多实例、进程树与命令窗口实现说明

- 单实例按 EXE 所在文件夹隔离：把文件夹路径统一小写后计算 64 位 FNV-1a 哈希，用它生成互斥体名 `Local\CmdTray.Instance.<hash>` 和隐藏窗口标题后缀。不同文件夹得到不同互斥体，因此可以同时运行；同一文件夹再次启动时会命中互斥体，并通过该文件夹唯一的窗口标题找到原实例窗口，向它发送显示编辑窗口的请求。每个副本都有独立的 `settings.ini`、通知图标、Job Object 和命令窗口。
- 隐藏的顶层窗口接收托盘回调与 `TaskbarCreated`，资源管理器重启后会自动重新注册图标。
- 托盘提示中的命令行来自已保存的 `settings.ini`：只在配置成功加载或保存后出现；从命令中跳过 cmd 内建命令段，提取第一个程序的名称并去掉目录和参数，最多保留 79 个字符。保存配置时会立即刷新托盘提示，启动、停止或自然结束时也会刷新状态。
- 每次“启动”都新建一个 Job Object，设置 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`；先以挂起方式创建 `cmd.exe`，加入作业后才恢复主线程，随后创建的任何子进程都会自动属于该作业。
- 启动使用 `CREATE_NEW_CONSOLE`，并把 `STARTUPINFO.wShowWindow` 设为 `SW_HIDE`：`cmd.exe` 拥有一个真实的控制台窗口，但默认不可见。请求隐藏窗口时 Windows Terminal 的默认终端代理不会接管，而是由经典控制台宿主承载，因此窗口句柄属于本工具的作业树，之后可以用 `ShowWindow` 显示或隐藏。
- 托盘进程通过 `AttachConsole(pid) → GetConsoleWindow() → FreeConsole()` 取得该控制台窗口句柄；启动时再次确保它为隐藏状态。“显示”调用 `ShowWindow(SW_SHOWNORMAL)` 并提到前台，“隐藏”调用 `ShowWindow(SW_HIDE)`。自然结束或停止后窗口随进程关闭，菜单回到灰色“显示”。
- “停止”调用 `TerminateJobObject`，然后关闭进程与作业句柄；关闭最后一个作业句柄还会触发 `KILL_ON_JOB_CLOSE` 作为兜底。即使最初的 `cmd.exe` 已退出，只要作业里还有进程，状态仍保持“运行中”，停止仍能清理它们。
- “退出”、Windows 会话结束、或工具自身进程意外终止时，作业句柄关闭都会清理仍属于该作业的进程。
- 托盘主线程每 250 ms 用 `QueryInformationJobObject(JobObjectBasicAccountingInformation)` 检查 `ActiveProcesses`；变为 0 时取得退出码并回到“已停止”。

## 项目结构

```text
main.c                          全部 Win32 逻辑（纯 C）
resource.h, app.rc, app.manifest 资源 ID、图标/清单资源、DPI 与视觉样式清单
build.ps1, build.cmd             MinGW 构建脚本
assets\stopped.ico, running.ico  多尺寸托盘图标
assets\icon-preview.png          图标预览
tools\make_icons.py              用 Pillow 重新生成图标（可选）
copy-cmd-tray.cmd               复制到指定文件夹并显式标为 Medium 的脚本
docs\editor-preview.png          编辑窗口实际截图
tests\smoke_test.py              消息级端到端冒烟测试
tests\tray_integration_test.py   真实 Shell_NotifyIcon 集成测试
tests\capture_window.py          用 PrintWindow 截取自己的编辑窗口
.gitignore                       忽略构建产物、运行配置和 Python 缓存
LICENSE                          MIT 许可证
```

`build\` 与 `dist\` 是构建生成目录，不纳入版本控制；`dist\CmdTray.exe` 是编译脚本生成的 64 位成品。

本工具不包含任何具体的服务程序或脚本；它只提供一个通用的系统托盘命令行启动入口。

## 许可证

本项目采用 [MIT 许可证](LICENSE)。
