# 分组规则机制（rules.ini）

规则文件位于插件目录 `plugin\mn.yg.autolaunch\rules.ini`，首次启动自动生成带完整注释的默认模板。用记事本编辑，**保存后 1 秒内自动生效**，无需重启 Maye Nano。

## 规则结构

```ini
[default]
cate=新装                ; 未命中任何规则时的兜底分类

[rule.N]                 ; 一条规则，N 为编号（可不连续）
path=06_Utilities_Portable  ; 条件①文件夹前缀，空=不限文件夹
name=                    ; 条件②exe 文件名关键字，空=不限文件名
cate=实用工具             ; 命中后收录到哪个分类（空=用 default）
action=auto              ; auto=收录 / ignore=忽略
enabled=1                ; 1=启用 0=停用
```

## 匹配条件

- `path`：exe 所在目录相对监听根目录的前缀，大小写不敏感。`path=04_Productivity\skills` 会命中其所有子目录
- `name`：exe 文件名（不含扩展名）包含的关键字，子串匹配
- 两者都写 = AND 关系；都留空的段会被当作无效规则忽略
- 只写 `name` 不写 `path` = 跨所有文件夹按文件名匹配

## 触发动作

| action | 行为 |
|---|---|
| `auto` | 收录进 `cate` 指定的分类（分类不存在自动创建） |
| `ignore` | 只登记"已见"，永不收录（适合不想被监听的目录） |

## 优先级与生效范围

- **编号即优先级**：`rule.1` 先于 `rule.2`，自上而下，命中第一条即停止
- **删除中间编号不影响其他规则**（解析器跳过空段继续扫描）
- **只影响之后新出现的 exe**：已收录的项目不会被移动或删除；`ignore` 也不会删除已有项目

## 场景示例

```ini
; 场景 1：不同文件夹归不同分类
[rule.1]
path=03_Design_Creative
cate=设计创意

; 场景 2：同一文件夹下按文件名细分（分组根目录并排多个单文件 exe）
[rule.2]
path=01_System_Tools
name=cc-switch
cate=网络切换

; 场景 3：临时目录里的东西不要收
[rule.3]
path=06_Utilities_Portable\temp
action=ignore

; 场景 4：跨文件夹按文件名匹配
[rule.4]
name=everything
cate=搜索工具
```

## 运行控制（[plugin] 段）

| 键 | 默认 | 说明 |
|---|---|---|
| `enabled` | 1 | 总开关；右键菜单切换后自动写回，重启保持 |
| `schedule` | always | `always` 始终 / `window` 按时段 / `manual` 仅手动 |
| `win_start` / `win_end` | 09:00 / 22:00 | window 模式时段，HH:MM，支持跨午夜 |
| `scan_interval_min` | 10 | 定时兜底扫描间隔（分钟），0=关闭 |
| `scan_on_change` | 1 | 目录写入触发扫描 |
| `settle_sec` | 5 | 文件静止判定等待秒数 |
| `max_depth` | 6 | 扫描深度上限（1~16） |
| `notify` | 1 | 收录成功弹提示 |
| `watch_dir` | `D:\Software_Toolkit` | 监听根目录，改成任意绝对路径后保存即热切换（新目录现有 exe 只登记不导入；想改回默认需显式写回 `D:\Software_Toolkit`） |

`manual` 模式会强制关闭自动扫描与兜底定时，唯一入口是右键菜单："立即扫描"（立刻扫一遍）与"收录现有软件"（把现有 exe 全部收录）。

## 配置坏了怎么办

- 语法损坏：日志出现 `rules.ini invalid, keeping previous rules`，插件继续用上次有效的规则
- 彻底重置：删除 rules.ini，重启 Maye Nano 自动生成默认模板
- 默认模板中 7 个编号文件夹各有一条规则，`cate` 先用默认分类占位，按需改成你的分类名
