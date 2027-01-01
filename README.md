# mn.yg.autolaunch

Maye Nano 自动收录插件：把软件解压或安装到 `D:\Software_Toolkit` 下任意文件夹后，**自动收录进 Maye Nano 快速启动器**，并按可自定义的规则自动归类到不同分类。全程无需任何手动操作。

## 功能特性

- **实时监听**：默认监听 `D:\Software_Toolkit` 目录（含子目录），exe 写完静止约 5 秒后自动收录；监听目录可在 `rules.ini` 用 `watch_dir` 改成任意路径，保存即热切换
- **无需操作窗口**：后台通过消息钩子主动通知主线程完成收录（不用先显示主窗口）
- **分组规则**：`rules.ini` 自定义"文件夹 / 文件名 → 分类"映射，自上而下匹配，支持 `ignore` 忽略动作，保存后 1 秒热生效
- **运行控制**：`[plugin]` 段配置启用模式（始终 / 指定时段 / 仅手动）、扫描间隔、深度等
- **去重与防误收**：与已有项目按路径去重；子组件识别（`App\App.exe` 布局、同名 exe、版本号目录）；0 字节与安装器/卸载器自动排除
- **手动触发**：右键菜单"立即扫描 / 收录现有软件"，随时手动收录

## 环境要求

- Windows 10 及以上，x64
- [Maye Nano](https://github.com/25H/MayeNano) 8.1.0 及以上（插件 SDK 5）
- 运行库已静态链接，无需额外安装 VC++ 运行库

## 安装（3 步）

1. 完全退出 Maye Nano（托盘图标右键退出）
2. 把 [Release](../../releases) 里的 `mn.yg.autolaunch.dll` 放到 `MayeNano安装目录\plugin\mn.yg.autolaunch\`（文件夹名必须与 DLL 同名）
3. 编辑 `MayeNano安装目录\cfg.json`，在顶层 `"plugin"` 数组里加一项 `"mn.yg.autolaunch"`，启动 Maye Nano

启动后插件会自动做首次全量扫描（只登记现有 exe，不会批量导入，约 20–40 秒，取决于软件数量）。之后放入新 exe，约 10 秒内出现在"新装"分类。

## 配置

插件目录下的 `rules.ini`（首次启动自动生成，记事本即可编辑，保存后 1 秒生效）：

```ini
[plugin]
schedule=always        ; always=始终 / window=按时段 / manual=仅手动
win_start=09:00        ; window 模式启用时段（支持跨午夜）
win_end=22:00
scan_interval_min=10   ; 定时兜底扫描间隔，0=关闭
watch_dir=D:\Software_Toolkit  ; 监听目录，可改成任意文件夹，保存即热切换

[rule.1]
path=06_Utilities_Portable   ; 匹配文件夹前缀（可留空）
name=                        ; 匹配 exe 文件名关键字（可留空）
cate=实用工具                 ; 收录到哪个分类（不存在自动创建）
action=auto                  ; auto=收录 / ignore=忽略
enabled=1                    ; 1=启用 0=停用
```

菜单入口：Maye Nano 项目列表**空白处右键** → 自动收录相关菜单。

## 构建

见 [docs/BUILD.md](docs/BUILD.md)。一键脚本：`scripts\deploy.bat`（编译 → 单测 → 冒烟 → 条件部署）。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 架构、线程模型、收录管线 |
| [docs/RULES.md](docs/RULES.md) | 规则机制详解与场景示例 |
| [docs/BUILD.md](docs/BUILD.md) | 编译环境与步骤 |
| [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | 常见问题排查实录 |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | 版本兼容矩阵与已知限制 |

## 许可证

本项目以 [MIT](LICENSE) 许可开源。

**声明**：Maye Nano 是 25H 开发的免费软件，版权归其作者所有，本项目与其无关，仅为个人学习目的的第三方扩展。编译本插件需要 Maye Nano 自带的插件 SDK 头文件（`SDK_MN.hpp`），该文件不从本仓库分发，请从官方发布包获取，其使用遵循原作者的授权条款。

## 致谢

- [Maye Nano](https://github.com/25H/MayeNano)（25H）——快速启动器本体与插件 SDK
- 社区用户在真机环境的测试反馈
