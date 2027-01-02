# 常见问题排查实录

按"现象 → 日志特征 → 原因 → 处理"组织，全部来自真机排查。日志位置：插件目录 `autolaunch.log`（超 1MB 自动轮转为 `.old`）。

## 1. 插件已加载，但放入新 exe 后一直没收录

**日志特征**：有 `candidate ready:` 但没有 `flush trigger`；或 `flush trigger` 的 `ready=0 pending=N` 长时间不变。

**原因与处理**：
- 候选在等待"静止判定"（写完 + 5 秒无变化 + 独占读成功）。解压大文件时属正常，等它写完
- 触发通道未接通：插件加载早于主窗口创建时会记 `WARN main window handle unavailable`（旧版）。新版在窗口显示/获焦/菜单打开/LoadComplete 时重试安装钩子，接通后立即处理积压。**任意一次打开主窗口即可触发兜底**
- 时段外或手动停用：日志有 `work state: disabled (auto scan paused)` 或 `work state: out of window (auto scan paused)`，恢复时打印 `work state: active (auto scan enabled)`；状态只在变化时写一次，不会刷屏。查 `plugin ctl:` 与 `work state:` 两行即可判断，无需用户手工排查

## 2. 收录了但 Maye Nano 里看不到

**日志特征**：`flush: added=N` 正常。

**原因与处理**：
- 项目收录进了"新装"（或规则指定）分类，但主窗口停在别的分类——切换分类查看
- Maye Nano 的数据文件按自己的节奏落盘：界面已显示但磁盘上的 `MDB.json` 未必是最新；**以界面为准，不要以 MDB.json 判断**

## 3. 启动后把整个目录树当成新软件灌入（历史事故）

**日志特征**：几十条 `candidate ready`；`flush: added=数百`。

**原因**：`seen.txt`（已见底账）以 CRLF 格式保存，而 MinGW 构建的 `std::getline` 读 CRLF 时保留行尾 `\r`，`Norm()` 只去尾反斜杠——全部键失配，插件把所有现存 exe 当新软件。

**处理**：0.2.0 起读取时剥离 `\r`、保存用二进制写 LF，此问题已根除。若用旧版遇到：删除插件目录 `seen.txt`，重启插件（会重新做首次登记，不批量导入），并升级插件。

## 4. 放入的 exe 被跳过

**日志特征**：`skip, already an item` / `skip, sub component of ...` / `rule ignore` / `rule ignore, registered without importing`。

**判定规则**：
- `already an item`：同一路径已是 Maye Nano 现有项目——正常去重
- `sub component of X <- Y`：判定为已收录软件的子组件（三条判定：主程序与目录同名 / 主程序与候选同名 / 目录名 = 主程序名+版本号，且主程序 exe 真实存在）
- `rule ignore`：命中了 `action=ignore` 规则——改 rules.ini 或删除该规则
- **日志里每条 skip 都写明原因**；被跳过的路径已登记 seen，改了规则后若想让它重新收录，需从 `seen.txt` 删除对应行（退出 Maye Nano 后操作）

## 5. 同目录放了两个 exe，只有一个被收录

设计行为：每个目录只收录一个"主程序"（按 exe 与目录同名、文件描述、GUI 属性打分），其余登记 seen。想让另一个也收录：在 rules.ini 用 `name=` 条件单独为它建一条规则并删除 seen.txt 里对应行；或者把它移到单独文件夹。

## 6. 插件加载失败 / 没有任何日志

- 检查 `cfg.json` 的 `plugin` 数组是否登记了 `"mn.yg.autolaunch"`，JSON 是否有效（可用 `python -m json.tool` 校验）
- 插件目录名、DLL 文件名、cfg.json 登记名三者必须完全一致
- DLL 必须为 x64；SDK 大版本不匹配时宿主会拒绝加载（SDK 5 ↔ Maye Nano 8.0+）
- 改 cfg.json 前先备份，且必须先退出 Maye Nano

## 7. 日志时间乱序

系统时钟被手动调整/同步跳变导致，日志时间取自本地时钟。插件内部计时（静止判定、扫描间隔）用的是单调时钟 `GetTickCount64`，不受影响。

## 8. 点「编辑分组规则」弹出 notepad 报错「无法找到 Windows 应用」

Windows 11 上裸调用 `notepad.exe` 可能命中 `WindowsApps` 下的 MSIX 占位符，Store 版记事本不接受 Shell 直接传文件路径。0.3.3 起改用 `GetSystemDirectoryW()\notepad.exe` 绝对路径并给参数加引号；升级 DLL 即可。若仍失败，`autolaunch.log` 会记录 `open rules.ini failed, shell result=N`（N≤32 为 Shell 错误码）。临时替代：直接双击插件目录下的 `rules.ini` 编辑。

## 9. 想换一个监听目录

在 `rules.ini` 的 `[plugin]` 段添加或修改：

```ini
watch_dir=D:\MyTools
```

保存后约 1 秒自动切换，日志出现 `watch_dir changed: 旧 -> 新`，**不用重启 Maye Nano**。新目录里已有的 exe 会先作为基线登记进 `seen.txt`（不批量导入），之后放进去的新软件才会自动收录。改回默认目录请显式写 `watch_dir=D:\Software_Toolkit`；仅删除这一行不会重置回默认，而是继续沿用当前目录。规则里的 `path` 始终相对当前监听根目录解释，换目录后需相应调整。

## 10. 停止使用插件

`cfg.json` 的 plugin 数组里删掉 `"mn.yg.autolaunch"` 并删除插件文件夹即可。seen.txt/rules.ini/日志都在插件文件夹内，一并删除不留残余；Maye Nano 里已收录的项目不受影响。
