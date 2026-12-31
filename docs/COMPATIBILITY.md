# 版本兼容矩阵与已知限制

## 兼容矩阵

| 组件 | 版本要求 | 说明 |
|---|---|---|
| Windows | 10+（x64） | 使用 ReadDirectoryChangesW / WH_GETMESSAGE / GetPrivateProfile* |
| Maye Nano | 8.1.0+（开发验证于 8.1.0.261227） | 插件 SDK 5 |
| 插件 SDK | 5 | **与宿主大版本耦合**：SDK 4（7.x 时代）编译的 DLL 在 8.0 已不能加载，SDK 升级需用新头文件重编 |
| 工具链 | MinGW-w64 GCC 13+ 或 MSVC v143 | C++17 |

## 已知限制

- **监听目录固定为 `D:\Software_Toolkit`**：可在 Maye Nano 插件配置（`watch_dir`）覆盖，但 rules.ini 的 path 匹配语义以监听根为基准
- **收录的启动项指向 exe 本身**：不支持自动解析 lnk / 注册卸载信息
- **一个目录只收录一个主程序**：多 exe 目录按打分选一个（见 TROUBLESHOOTING 第 5 条）
- **首次扫描耗时与目录规模成正比**：数千 exe 约需 20~40 秒（每秒有空闲让路）；期间退出会保留"首次运行"标记，下次重启重新登记
- **Maye Nano 数据落盘有自己的节奏**：插件 AddItem 成功不代表磁盘 MDB.json 已更新，以界面为准
- **多实例无保护**：同一 Maye Nano 只应登记一次本插件
- **中文环境假设**：日志/规则模板假定 UTF-8/UTF-16 能正确显示；`seen.txt` 内容为小写 UTF-8 路径

## 与 Maye Nano Script 的关系

Maye Nano 内置的 JavaScript Script 框架**不能替代本插件**：Script 没有文件监听 API，也没有添加项目的 API（`RunItem` 只能运行已有项目）。Script 适合做收录后的后续动作（如自动清理解压包），`examples/script_scan.js` 是一个定时轮询 + 弹窗提醒的实验性示例（未真机验证）。

## 许可与合规

- 本插件代码：MIT
- Maye Nano：免费软件（非开源），版权归 25H；其 SDK 头文件不从本仓库分发
- 项目不收集任何数据、无网络访问
