# 架构与线程模型

## 一句话概述

插件 DLL 被加载进 Maye Nano 主进程：后台线程负责"发现新 exe"，主线程负责"调用 Maye Nano 接口收录"，两者通过待加入队列 + 消息钩子衔接。

## 核心不变量（改代码前必读）

**Maye Nano 插件 SDK 的所有接口（`mn::item::Add`、`mn::cate::*` 等）只能在主线程调用。** 这是整个设计的根源约束：

- 后台线程（监听 + 扫描 + 静止判定）绝不能直接调 SDK
- 后台线程把就绪候选放进 `g_ready` 队列，然后请求主线程执行一次 flush
- 主线程的触发途径：主窗口显示 / 获焦 / 菜单打开 / 全部插件加载完成 四个 SDK 事件，以及 WH_GETMESSAGE 消息钩子

## 收录管线（数据流）

```
ReadDirectoryChangesW（后台线程，递归监听 D:\Software_Toolkit）
        │ 目录有写入 → g_dirty
        ▼
Scan()（后台线程）：
  递归枚举 exe（深度 ≤ max_depth，跳过排除目录/文件名）
  与 seen 底账比对 → 每个目录取"未见过的 exe"中得分最高者为主程序
  命中 ignore 规则的目录只登记不收录
  其余进入 g_pending（等待静止判定）
        ▼
ProcessPending()（后台线程，每秒）：
  文件大小 ≥5 秒不变 + 能以独占读打开 + 大小 > 0
  → 移入 g_ready 并登记 seen → RequestFlush()
        ▼
主线程 flush（钩子消息或窗口事件触发）：
  与 Maye Nano 现有项目按"同一路径"去重
  子组件判定（UnderExistingSoftware：主程序名/目录名/版本号目录 + exe 存在性）
  规则匹配（rules.ini）决定分类或忽略
  → mn::cate::Add/Get → mn::item::Add
```

## 消息钩子（主动通知）

SDK 事件只在用户操作窗口时到来，不能满足"放完 exe 自动收录"。插件在主线程安装了一个 `WH_GETMESSAGE` 线程钩子，后台线程 `PostMessageW(主窗口, WM_APP+X)`，主线程取消息时钩子回调里执行 flush——**不依赖用户操作窗口**。

主窗口在插件加载之后才创建，所以钩子采用**惰性安装**：加载时拿不到句柄就记 WARN，在之后每个主线程事件里重试，接通后立即 flush 一次积压候选。

## 已见底账（seen.txt）

- 位置：插件目录，每行一个规范化路径（小写、去尾反斜杠）
- 作用：登录过的 exe 永不重复收录；用户手动删除的项目也借此不被重复加入
- **格式契约：读取时剥离行尾 `\r` 与空白；写入用二进制模式写 LF**。历史教训：MinGW 构建的 `std::getline` 不剥 `\r`，CRLF 文件曾导致 1557 个键全部失配、整目录树被误收录（详见 TROUBLESHOOTING 第 3 条）
- 首次运行保护：`seen.txt` 不存在时执行"首次扫描"——现有 exe 全部登记但不收录；首次扫描若被中断（中途停用/退出），保留首次标记下次重来

## 规则引擎（rules.ini）

- `GetPrivateProfileStringW` 读取；模板用 `WriteUtf16File` 写 UTF-16 LE（带 BOM）保证中文分类名正确
- 工作线程每秒比对文件 mtime，变化即重载（含 `[plugin]` 运行控制段），**编号可不连续**
- 热重载期间所有读取持同一把互斥锁；规则匹配核心是纯函数 `MatchRule(relDirLower, exeStemLower, rules)`（可独立单测）

## 运行控制（[plugin] 段）

`g_enabled`（总开关，菜单切换写回 ini 持久化）与 `ScheduleAllowsNow()`（window 模式时段判定）共同决定工作线程每秒循环是否工作。时段外仅暂停自动行为，监听句柄保留，恢复后继续。

### 监听目录热切换（watch_dir）

`LoadConfig()` 从 Maye Nano 插件配置读取 `watch_dir`（默认 `D:\Software_Toolkit`）；`LoadPluginCtl()` 每秒热重载时若发现 `rules.ini` 的 `[plugin] watch_dir` 与当前目录不同，记录 `watch_dir changed: old -> new` 并更新 `g_cfg.watchDir`。随后 `WorkerMain()` 检测到变化：关闭旧 `ReadDirectoryChangesW` 句柄 → 打开新目录并重新 `IssueWatch()` → 置 `g_baseline=true`，使新目录现有的 exe 只登记进 `seen.txt` 而不批量导入 → 置 `g_dirty=true` 触发一次扫描。路径前缀规则中的 `path` 始终相对当前监听根目录解释。

## 模块位置索引（src/p_autolaunch.cpp）

| 区段 | 内容 |
|---|---|
| 工具函数 | `Lower`/`Norm`/`U82W`/`W2U8` |
| 配置与全局 | `LoadConfig`（Maye Nano 插件配置接口）+ `g_seen`/`g_pending`/`g_ready`/`g_rules`/`g_ctl` |
| 分组规则 | `LoadRules`/`LoadRulesImpl`/`MatchRule`/`WriteDefaultRules`/`LoadPluginCtl` |
| 已处理记录 | `LoadSeen`/`SaveSeen`（`\r` 剥离 + 二进制 LF） |
| 过滤与判定 | `IsExcludedName`/`IsExcludedDir`/`Score`/`UnderExistingSoftware` |
| 工作线程 | `Walk`/`Scan`/`ProcessPending`/`WorkerMain` |
| 主线程收录 | `CollectItemDirsOf`/`ResolveCate`/`Flush` |
| 菜单与事件 | `OnMenuCreate`/`OnMenuItem`/`OnLoad`/`OnDestroy`/钩子安装 |
