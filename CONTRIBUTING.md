# 贡献指南

欢迎 Issue 与 PR。改代码前请先读 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

## 必须遵守的不变量

1. **SDK 接口只能在主线程调用**（`mn::item::*`、`mn::cate::*` 等）。后台线程只能操作内存结构并通过 `RequestFlush()` 请求主线程
2. **seen.txt 格式契约**：读侧剥离行尾 `\r`/空白，写侧二进制模式写 LF。改这段前先看 TROUBLESHOOTING 第 3 条的历史事故
3. **rules.ini 热重载**：任何新配置必须走 `[plugin]` / `[rule.N]` 的 ini 读取路径，保持 1 秒热生效与"损坏回退旧配置"行为
4. **向后兼容**：不能假设用户已升级——旧格式 seen.txt（含 CRLF）必须能正确加载

## 提交 PR 的要求

1. 判定/解析逻辑改动必须补 `tests/rule_test.cpp` 用例（现有用例是回归基线，`fails=0` 才能合入）
2. 涉及收录管线的改动附 `tests/test_host.cpp` 冒烟输出（不需要 Maye Nano 环境）
3. 用户可见行为变化同步更新 README / CHANGELOG / docs 对应章节
4. 保持中文注释风格；日志用 `Log("INFO|WARN|ERROR", ...)` 英文键 + 必要中文内容
5. 一次 PR 聚焦一件事，不做顺手重构

## 本地验证清单

```bat
scripts\deploy.bat   :: 编译 → 单测 → 冒烟 → （可选）部署
```

部署会在 Maye Nano 运行时自动拒绝——真机验证请退出 Maye Nano 后重跑，或在脚本第 5 步截止。

## 报告问题

提 Issue 时附上 `autolaunch.log` 相关片段（**先自行抹掉个人路径**）与 Maye Nano 版本号（菜单或关于页可查）。日志时间乱序属正常（系统时钟跳变），注明实际时间顺序即可。
