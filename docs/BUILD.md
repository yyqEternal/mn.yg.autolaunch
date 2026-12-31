# 编译指南

## 环境要求

| 项 | 要求 |
|---|---|
| 工具链 | MinGW-w64 g++（GCC 13+，开发环境为 15.2）或 MSVC v143 |
| 标准 | C++17 |
| 目标 | x64（Maye Nano 为 64 位） |
| SDK | Maye Nano 自带插件 SDK（`SDK_MN.hpp`，版本 5，需 Maye Nano 8.0+） |

## 第 0 步：获取 SDK 头文件（合规要求）

本仓库**不包含** `SDK_MN.hpp`（它是 Maye Nano 免费软件的组成部分，不经原作者许可不随第三方仓库分发）：

1. 安装 Maye Nano 8.1+
2. 在其安装目录下找到 `plugin\SDK\SDK_MN.hpp`
3. 放到本仓库的 `build\SDK_MN.hpp` 位置，或按下方路径变量配置

## 一键构建（推荐）

```bat
scripts\deploy.bat
```

脚本自动完成：准备 SDK 头文件 → 编译 → 规则单测 → 冒烟测试 → 检查 Maye Nano 进程 → 备份并部署 + 字节级校验。Maye Nano 正在运行时会拒绝部署并提示先退出。

## 手动编译

```bat
:: 1. 去掉 SDK 头文件中 MSVC 专用的 #pragma region/endregion（MinGW 不认）
findstr /V /C:"#pragma region" /C:"#pragma endregion" "%SDK_DIR%\SDK_MN.hpp" > build\SDK_MN.hpp

:: 2. 编译插件（运行库静态链接，产物不依赖 VC++/libstdc++ 运行库）
g++ -std=c++17 -O1 -shared -static -static-libgcc -static-libstdc++ ^
    -Wall -Wextra -DUNICODE -D_UNICODE -I"build" ^
    src\p_autolaunch.cpp -o mn.yg.autolaunch.dll ^
    -lversion -lshell32 -luser32

:: 3. 部署到 plugin\mn.yg.autolaunch\ 并在 cfg.json 的 plugin 数组登记
```

## 测试

| 测试 | 内容 | 运行方式 |
|---|---|---|
| 规则单测（`tests/rule_test.cpp`） | 规则匹配 12 例 + ini 解析 10 例 | `g++ -std=c++17 -O0 -static rule_test.cpp -o rule_test.exe && rule_test.exe`，期望 `fails=0` |
| 时段单测 | HH:MM 解析 + 时段判定（含跨午夜）15 例 | 同上模式 |
| 冒烟测试（`tests/test_host.cpp`） | 用假接口指针加载 DLL，验证导出/订阅/首次扫描/卸载，不依赖 Maye Nano | `g++ -std=c++17 -O0 -static -municode test_host.cpp -o test_host.exe && test_host.exe <dll绝对路径>`，期望退出码 0 |

MSVC 编译注意：SDK 头文件为 MSVC 设计，无需 strip pragma；`#pragma comment(lib, ...)` 按需添加 `version.lib shell32.lib user32.lib`。

## 已知构建坑

- **MinGW 的 `std::getline` 不剥 CRLF 的 `\r`**（与 MSVC 行为不一致）：源码已在 `LoadSeen` 统一剥离，但自己新增的文本读取也要注意
- 编译期内存不足：提交内存紧张时 g++ 可能报 out of memory，关闭大内存占用程序后重试
- MSYS/Git Bash 会篡改含反斜杠的命令行参数：在 bash 里写 Windows 路径正则/参数时建议改用 Python
