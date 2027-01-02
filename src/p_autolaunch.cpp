// mn.yg.autolaunch - Maye Nano 插件：自动收录（骨架）
// 监听目录下新出现的 exe，文件写完并静止后，自动加入 Maye Nano 的指定分类。
// 要求：Maye Nano 8.0+ / SDK 5 / C++17 / x64。
// 线程模型：目录监听与扫描在工作线程；所有 SDK 的项目/分类操作只在主线程回调里做。

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <shellapi.h>
#include "SDK_MN.hpp"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

MN_PLUGIN_EXPORT mn::PLUGIN_INFO _MN_PLUGIN_INFO(void* fn, void* ctx);   // 插件入口声明（取自身目录时用到）

// ------------------------------------------------------------------ 字符串工具

static std::string W2U8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring U82W(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

// 路径键：统一小写，去掉末尾的反斜杠（盘符根目录除外）
static std::wstring Norm(std::wstring p) {
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    return Lower(p);
}

static bool ContainsI(const std::wstring& s, const wchar_t* part) {
    return Lower(s).find(Lower(part)) != std::wstring::npos;
}

static bool HasExt(const fs::path& p, const wchar_t* ext) {
    return _wcsicmp(p.extension().c_str(), ext) == 0;
}

// ------------------------------------------------------------------ 配置与全局状态

struct Config {
    std::wstring watchDir;    // 监听目录
    std::string cateName;     // 收录到哪个分类（不存在则创建）
    DWORD       settleMs = 5000;   // 文件静止多久才算写完
    int         maxDepth = 6;      // 相对监听目录的最大扫描深度（D:\Software_Toolkit\03_Tools\App\bin\App.exe 为第 4 层）
    bool        notify = true;     // 收录后是否弹出提示
    std::wstring selfDir;     // 插件自身目录（日志、记录文件放这里）
};

static Config g_cfg;

struct Pending {
    std::wstring        exe;
    unsigned long long  size = 0;
    ULONGLONG           firstSeen = 0;
};

struct Ready {
    std::wstring exe;
    int          attempts = 0;
};

static std::mutex              g_mtx;
static std::deque<Pending>     g_pending;   // 等待"静止"的文件
static std::deque<Ready>       g_ready;     // 已静止，等待主线程加入
static std::set<std::wstring>  g_seen;      // 已处理过的 exe（含用户手动删除的，永不重复收录）
using Stems = std::map<std::wstring, std::set<std::wstring>>;   // 目录 -> 该目录下已有项目的主程序名（小写）
static Stems                   g_addedDirs; // 本次运行已收录的目录（一个目录只收一个）
static bool                    g_seenDirty = false;

// 分组规则：自上而下匹配，命中第一条生效；未命中走默认分类
struct Rule {
    int          id;        // ini 里的编号（rule.N 的 N），仅用于日志展示
    std::wstring path;      // 匹配条件①：相对监听目录的文件夹前缀（空 = 不限文件夹）
    std::wstring name;      // 匹配条件②：exe 文件名包含的关键字（空 = 不限文件名）
    std::wstring cate;      // 触发动作：收录到哪个分类
    bool         ignore;    // 触发动作：true = 忽略（只登记不再收录）
    bool         enabled;   // 0 = 停用，不参与匹配
};
static std::vector<Rule>        g_rules;
static std::wstring             g_defaultCate;   // 未命中任何规则时的分类
static std::atomic<ULONGLONG>   g_rulesMtime{ 0 };   // rules.ini 最后修改时间（热重载用）

static std::thread       g_thread;
static HANDLE            g_stop = nullptr;
static std::atomic<bool> g_enabled{ true };

// 运行控制（rules.ini [plugin] 段，改后 1 秒内热生效）
enum class ScheduleMode { Always, Window, Manual };
struct PluginCtl {
    ScheduleMode mode = ScheduleMode::Always;
    int  winStartMin = 540;      // 窗口起点，自 0 点的分钟数（默认 09:00）
    int  winEndMin   = 1320;     // 窗口终点（默认 22:00）；起 > 终表示跨午夜
    int  scanIntervalMin = 10;   // 兜底扫描间隔（分钟），0 = 关闭定时兜底
    bool scanOnChange = true;    // 目录有写入时是否触发扫描
};
static PluginCtl g_ctl;

// "HH:MM" → 自 0 点的分钟数；格式错返回 -1
static int ParseHHMM(const std::wstring& s) {
    std::size_t pos = s.find(L':');
    if (pos == std::wstring::npos || pos == 0 || pos + 1 >= s.size()) return -1;
    int h = 0, m = 0;
    try {
        h = std::stoi(s.substr(0, pos));
        m = std::stoi(s.substr(pos + 1));
    } catch (...) { return -1; }
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 60 + m;
}

// 当前分钟是否在窗口内（支持跨午夜：起 > 终）
static bool InWindow(int nowMin, int startMin, int endMin) {
    if (startMin == endMin) return true;                       // 相等视为全天
    if (startMin < endMin) return nowMin >= startMin && nowMin < endMin;
    return nowMin >= startMin || nowMin < endMin;
}
static std::atomic<bool> g_dirty{ true };     // 目录有变化，需要扫描
static std::atomic<bool> g_scanNow{ false };  // 菜单手动触发
static std::atomic<bool> g_forceAll{ false }; // 强制把现有 exe 也当作新候选（菜单"收录现有软件"）
static bool                    g_baseline = false;   // 首次运行标记：seen.txt 不存在时置位

// 主线程投递：SDK 的接口只能在主线程调用，而主线程只在窗口事件里回调插件。
// 后台线程发现候选后，向主窗口投递一条消息；主线程取消息时会经过下面安装的线程钩子，
// 钩子就在主线程里执行加入操作。这样不需要用户操作窗口也能及时收录。
static const UINT              WM_MN_FLUSH = WM_APP + 0x4D4E;
static HWND                    g_hwndMain  = nullptr;
static HHOOK                   g_hook      = nullptr;
static std::atomic<bool>       g_flushPosted{ false };
static void RequestFlush();     // 后台线程调用：请求主线程执行一次加入

static void LoadConfig() {
    g_cfg.watchDir = U82W(mn::system::GetCfgItem("watch_dir", "D:\\Software_Toolkit", 1024));
    g_cfg.cateName = mn::system::GetCfgItem("cate_name", "\xE6\x96\xB0\xE8\xA3\x85", 200);  // "新装"
    try {
        g_cfg.settleMs = 1000UL * std::stoul(mn::system::GetCfgItem("settle_sec", "5"));
        g_cfg.maxDepth = std::stoi(mn::system::GetCfgItem("max_depth", "6"));
    }
    catch (...) { g_cfg.settleMs = 5000; g_cfg.maxDepth = 6; }
    g_cfg.notify   = mn::system::GetCfgItem("notify", "1") != "0";

    // 配置项不存在时 SDK 可能返回空串，此时回落到默认值
    if (g_cfg.watchDir.empty()) g_cfg.watchDir = L"D:\\Software_Toolkit";
    if (g_cfg.cateName.empty()) g_cfg.cateName = "\xE6\x96\xB0\xE8\xA3\x85";   // "新装"

    if (g_cfg.settleMs < 1000) g_cfg.settleMs = 1000;
    if (g_cfg.maxDepth < 1 || g_cfg.maxDepth > 16) g_cfg.maxDepth = 6;

    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&_MN_PLUGIN_INFO), &h);
    wchar_t buf[1024]{};
    GetModuleFileNameW(h, buf, 1024);
    g_cfg.selfDir = fs::path(buf).parent_path().wstring();
}

// ------------------------------------------------------------------ 分组规则（rules.ini，改动后 1 秒内自动生效）

static void Log(const char* level, const std::string& msg);   // 定义在下方日志区
static void LoadPluginCtl();                                  // 定义在下方（rules.ini [plugin] 段）

static std::wstring RulesPath() { return fs::path(g_cfg.selfDir) / L"rules.ini"; }

static ULONGLONG RulesMtime() {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(RulesPath().c_str(), GetFileExInfoStandard, &fa)) return 0;
    return (static_cast<ULONGLONG>(fa.ftLastWriteTime.dwHighDateTime) << 32) | fa.ftLastWriteTime.dwLowDateTime;
}

// 写 UTF-16 LE（带 BOM）文本文件，GetPrivateProfileStringW 才能正确读出中文分类名
static void WriteUtf16File(const std::wstring& path, const std::wstring& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { Log("ERROR", "write rules.ini failed"); return; }
    const WORD bom = 0xFEFF;
    DWORD wr = 0;
    WriteFile(h, &bom, 2, &wr, nullptr);
    WriteFile(h, content.c_str(), static_cast<DWORD>(content.size() * sizeof(wchar_t)), &wr, nullptr);
    CloseHandle(h);
}

// 生成默认 rules.ini：带完整说明的模板，7 个编号文件夹各一条规则，分类先用默认占位
static void WriteDefaultRules() {
    static const wchar_t* groups[] = { L"01_System_Tools", L"02_Development", L"03_Design_Creative",
        L"04_Productivity", L"05_Network_Security", L"06_Utilities_Portable", L"07_Media_Players", nullptr };
    const std::wstring u8cate = U82W(g_cfg.cateName);
    std::wstring s =
        L"; ==============================================================\r\n"
        L"; 自动收录插件 · 分组规则配置（记事本编辑，保存后 1 秒内自动生效）\r\n"
        L";\r\n"
        L"; [default] 未命中任何规则时使用\r\n"
        L";   cate      收录到哪个分类（分类不存在会自动创建）\r\n"
        L";\r\n"
        L"; [rule.N]  一条规则，N 为编号。编号越小优先级越高，自上而下匹配，\r\n"
        L";           命中第一条就停止，后面的规则不再看。\r\n"
        L";   path     匹配条件①：相对监听目录的文件夹前缀（留空 = 不限文件夹）\r\n"
        L";            例：path=06_Utilities_Portable\r\n"
        L";            例：path=04_Productivity\\skills\r\n"
        L";   name     匹配条件②：exe 文件名包含的关键字（留空 = 不限文件名）\r\n"
        L";            用于同一文件夹下的不同 exe 归不同分类\r\n"
        L";            例：name=cc-switch\r\n"
        L";            path 和 name 同时写 = 两个条件都要满足\r\n"
        L";   cate     触发动作：命中后收录到哪个分类\r\n"
        L";   action   触发动作：auto=自动收录   ignore=忽略（只登记，永不收录）\r\n"
        L";   enabled  1=启用   0=停用（停用后这条规则不参与匹配，但不删除）\r\n"
        L";\r\n"
        L"; 新增规则：复制一段 [rule.N]，编号用下一个未占用的数字\r\n"
        L"; 编辑规则：直接改对应段里的值\r\n"
        L"; 停用规则：把该段的 enabled 改成 0\r\n"
        L"; 删除规则：整段删掉。编号可以不连续，不影响其他规则\r\n"
        L"; 生效范围：只影响之后新出现的 exe，已收录的项目不会被移动或删除\r\n"
        L"; 配置坏了：把这个文件删掉，重启 Maye Nano 会重新生成默认模板\r\n"
        L"; ==============================================================\r\n"
        L"\r\n"
        L"; --------------------------------------------------------------\r\n"
        L"; [plugin] 运行控制（可选段，整段删掉 = 全部用默认值）\r\n"
        L";   enabled            总开关 1=启用 0=停用（右键菜单切换也会写回这里，重启保持）\r\n"
        L";   schedule           启用方式：\r\n"
        L";                        always = 始终启用（默认）\r\n"
        L";                        window = 只在 win_start~win_end 时段内自动工作，其余时间休眠\r\n"
        L";                        manual = 关闭一切自动扫描，只响应右键菜单的手动操作\r\n"
        L";   win_start/win_end  window 模式的启用时段，格式 HH:MM，支持跨午夜（如 22:00 到 08:00）\r\n"
        L";   scan_interval_min  定时兜底扫描间隔（分钟），0 = 关闭定时兜底（默认 10）\r\n"
        L";   scan_on_change     文件夹有写入时自动扫描 1=开 0=关（默认开）\r\n"
        L";   settle_sec         新 exe 写完后等待多少秒才收录（默认 5）\r\n"
        L";   max_depth          最多扫描到第几层（默认 6）\r\n"
        L";   notify             收录成功是否弹提示 1=开 0=关（默认开）\r\n"
        L";   watch_dir          监听目录（默认 D:\\Software_Toolkit）。取消下面这行的注释并填你的路径即可修改，\r\n"
        L";                      保存后自动切换：新目录里的现有 exe 只登记不导入，之后放入的新软件才会收录\r\n"
        L"; watch_dir=D:\\MyTools\r\n"
        L"; 手动触发入口：项目列表空白处右键 →「自动收录：立即扫描」立刻扫一遍；\r\n"
        L";   「自动收录：收录现有软件」把目录里已有 exe 全部收录\r\n"
        L"; --------------------------------------------------------------\r\n"
        L"[plugin]\r\n"
        L"enabled=1\r\n"
        L"schedule=always\r\n"
        L"win_start=09:00\r\n"
        L"win_end=22:00\r\n"
        L"scan_interval_min=10\r\n"
        L"scan_on_change=1\r\n"
        L"settle_sec=5\r\n"
        L"max_depth=6\r\n"
        L"notify=1\r\n"
        L"\r\n"
        L"[default]\r\n"
        L"cate=" + u8cate + L"\r\n"
        L"\r\n";
    wchar_t sec[16];
    for (int i = 0; groups[i]; ++i) {
        swprintf(sec, 16, L"[rule.%d]\r\n", i + 1);
        s += sec;
        s += std::wstring(L"path=") + groups[i] + L"\r\n";
        s += L"cate=" + u8cate + L"\r\n";
        s += L"action=auto\r\n";
        s += L"enabled=1\r\n\r\n";
    }
    WriteUtf16File(RulesPath(), s);
    Log("INFO", "rules.ini not found, default template written");
}

// 读 ini。文件不存在或 [default] cate 缺失时返回 false（保留旧规则继续用）。
// 编号可以不连续：被删除的段直接跳过，不影响后面的规则
static bool LoadRulesImpl(std::vector<Rule>& out, std::wstring& defCate) {
    wchar_t buf[300]{};
    GetPrivateProfileStringW(L"default", L"cate", L"", buf, 300, RulesPath().c_str());
    if (!buf[0]) return false;
    defCate = buf;
    out.clear();
    for (int n = 1; n <= 64; ++n) {
        wchar_t sec[16];
        swprintf(sec, 16, L"rule.%d", n);
        Rule r;
        r.id = n;
        GetPrivateProfileStringW(sec, L"path", L"", buf, 300, RulesPath().c_str());
        r.path = Norm(buf);
        GetPrivateProfileStringW(sec, L"name", L"", buf, 300, RulesPath().c_str());
        r.name = Lower(buf);
        if (r.path.empty() && r.name.empty()) continue;   // path+name 全空 = 段不存在（被删除）或垃圾段：跳过，继续扫后面的编号
        GetPrivateProfileStringW(sec, L"cate", L"", buf, 300, RulesPath().c_str());
        r.cate = buf;
        if (r.cate.empty()) r.cate = defCate;
        wchar_t act[16]{};
        GetPrivateProfileStringW(sec, L"action", L"auto", act, 16, RulesPath().c_str());
        r.ignore = _wcsicmp(act, L"ignore") == 0;
        r.enabled = GetPrivateProfileIntW(sec, L"enabled", 1, RulesPath().c_str()) != 0;
        out.push_back(std::move(r));
    }
    return true;
}

static void LoadRules() {
    std::error_code ec;
    if (!fs::exists(RulesPath(), ec)) { WriteDefaultRules(); }
    std::vector<Rule> fresh;
    std::wstring defCate = U82W(g_cfg.cateName);
    if (!LoadRulesImpl(fresh, defCate)) { Log("WARN", "rules.ini invalid, keeping previous rules"); return; }
    std::lock_guard<std::mutex> lk(g_mtx);
    g_rules = std::move(fresh);
    if (!defCate.empty()) g_defaultCate = defCate;
    if (g_defaultCate.empty()) g_defaultCate = U82W(g_cfg.cateName);
    g_rulesMtime.store(RulesMtime());
    LoadPluginCtl();
    Log("INFO", "rules loaded: " + std::to_string(g_rules.size()) + " group(s), default cate = " + W2U8(g_defaultCate));
}

// 读 rules.ini 的 [plugin] 段（运行控制）。enabled 键同步到 g_enabled（菜单开关也写回这里，持久化）
static void LoadPluginCtl() {
    const std::wstring ini = RulesPath();
    wchar_t buf[64]{};
    auto rd = [&](const wchar_t* key, const wchar_t* def) {
        GetPrivateProfileStringW(L"plugin", key, def, buf, 64, ini.c_str());
        return std::wstring(buf);
    };
    g_enabled.store(GetPrivateProfileIntW(L"plugin", L"enabled", 1, ini.c_str()) != 0);
    // watch_dir：ini 有值则覆盖监听目录（空 = 保持默认）；变更在 WorkerMain 里热切换（重建监听 + 重新登记新目录）
    wchar_t wdbuf[300]{};
    GetPrivateProfileStringW(L"plugin", L"watch_dir", L"", wdbuf, 300, ini.c_str());
    if (wdbuf[0]) {
        std::wstring nd = std::wstring(wdbuf);
        while (nd.size() > 3 && nd.back() == L'\\') nd.pop_back();
        if (!nd.empty() && Norm(nd) != Norm(g_cfg.watchDir)) {
            Log("INFO", "watch_dir changed: " + W2U8(g_cfg.watchDir) + " -> " + W2U8(nd));
            g_cfg.watchDir = nd;
        }
    }
    std::wstring sch = rd(L"schedule", L"always");
    if (_wcsicmp(sch.c_str(), L"window") == 0) g_ctl.mode = ScheduleMode::Window;
    else if (_wcsicmp(sch.c_str(), L"manual") == 0) g_ctl.mode = ScheduleMode::Manual;
    else g_ctl.mode = ScheduleMode::Always;
    std::wstring ws = rd(L"win_start", L"09:00");
    std::wstring we = rd(L"win_end", L"22:00");
    int s = ParseHHMM(ws), e = ParseHHMM(we);
    if (s >= 0) g_ctl.winStartMin = s;
    if (e >= 0) g_ctl.winEndMin = e;
    g_ctl.scanIntervalMin = GetPrivateProfileIntW(L"plugin", L"scan_interval_min", 10, ini.c_str());
    g_ctl.scanOnChange = GetPrivateProfileIntW(L"plugin", L"scan_on_change", 1, ini.c_str()) != 0;
    // settle_sec / max_depth / notify：ini 有值则优先于 Maye Nano 插件配置
    std::wstring v = rd(L"settle_sec", L"");
    if (!v.empty()) { try { g_cfg.settleMs = 1000UL * std::stoul(v); } catch (...) {} }
    v = rd(L"max_depth", L"");
    if (!v.empty()) { try { g_cfg.maxDepth = std::stoi(v); } catch (...) {} }
    if (g_cfg.settleMs < 1000) g_cfg.settleMs = 1000;
    if (g_cfg.maxDepth < 1 || g_cfg.maxDepth > 16) g_cfg.maxDepth = 6;
    v = rd(L"notify", L"");
    if (!v.empty()) g_cfg.notify = (v != L"0");
    if (g_ctl.mode == ScheduleMode::Manual) { g_ctl.scanOnChange = false; g_ctl.scanIntervalMin = 0; }   // manual：关掉一切自动触发，只响应菜单
    const wchar_t* modeName = g_ctl.mode == ScheduleMode::Window ? L"window"
                            : g_ctl.mode == ScheduleMode::Manual ? L"manual" : L"always";
    Log("INFO", "plugin ctl: enabled=" + std::string(g_enabled.load() ? "1" : "0")
        + " schedule=" + W2U8(modeName)
        + (g_ctl.mode == ScheduleMode::Window
            ? " window=" + W2U8(ws) + "-" + W2U8(we) : "")
        + " scan_interval=" + std::to_string(g_ctl.scanIntervalMin) + "min"
        + " scan_on_change=" + std::string(g_ctl.scanOnChange ? "1" : "0"));
}

// 当前是否处于配置时段（always/manual 视为全天；window 按 InWindow 判定，支持跨午夜）
static bool CurrentWindowAllows() {
    if (g_ctl.mode != ScheduleMode::Window) return true;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    return InWindow(t.wHour * 60 + t.wMinute, g_ctl.winStartMin, g_ctl.winEndMin);
}

// 工作态：停用优先于时段外。状态变化写日志，让 autolaunch.log 单独就能判断「为何没收录」
enum class WorkState { Disabled, OutOfWindow, Active };
static WorkState CurrentWorkState(bool enabled, bool inWindow) {
    if (!enabled) return WorkState::Disabled;
    return inWindow ? WorkState::Active : WorkState::OutOfWindow;
}
static const char* WorkStateLabel(WorkState s) {
    switch (s) {
    case WorkState::Disabled:    return "disabled";
    case WorkState::OutOfWindow: return "out of window";
    default:                     return "active";
    }
}

// 纯函数便于单测：relDirLower = exe 父目录相对监听目录的小写路径；exeStemLower = exe 文件名小写。
// path 与 name 都要满足才算命中（两个条件其中一个为空 = 该条件不限）
static const Rule* MatchRule(const std::wstring& relDirLower, const std::wstring& exeStemLower, const std::vector<Rule>& rules) {
    for (const auto& r : rules) {
        if (!r.enabled) continue;
        if (!r.path.empty() && !(relDirLower == r.path || relDirLower.rfind(r.path + L"\\", 0) == 0)) continue;
        if (!r.name.empty() && exeStemLower.find(r.name) == std::wstring::npos) continue;
        return &r;
    }
    return nullptr;
}

// 候选 exe 命中的规则（在 g_rules 里找）；返回的指针只在持锁期间有效
static const Rule* RuleFor(const fs::path& exe) {
    std::wstring rel = Norm(exe.parent_path().wstring());
    const std::wstring root = Norm(g_cfg.watchDir);
    if (rel.rfind(root + L"\\", 0) == 0) rel = rel.substr(root.size() + 1);
    else if (rel == root) rel.clear();
    return MatchRule(rel, Lower(exe.stem().wstring()), g_rules);
}

// 分类决策：返回 (分类名, 是否忽略)。rule->cate 为空时回退默认分类
static std::pair<std::wstring, bool> CateDecision(const fs::path& exe) {
    std::lock_guard<std::mutex> lk(g_mtx);
    const Rule* r = RuleFor(exe);
    if (r && r->ignore) return { {}, true };
    std::wstring cate = (r && !r->cate.empty()) ? r->cate : g_defaultCate;
    if (cate.empty()) cate = U82W(g_cfg.cateName);
    return { cate, false };
}

// ------------------------------------------------------------------ 日志

static std::mutex g_logMtx;

static void Log(const char* level, const std::string& msg) {
    std::lock_guard<std::mutex> lk(g_logMtx);
    fs::path p = fs::path(g_cfg.selfDir) / "autolaunch.log";
    std::error_code ec;
    if (fs::exists(p, ec) && fs::file_size(p, ec) > 1024 * 1024) {
        fs::path old = p; old.replace_extension(L".old");
        fs::remove(old, ec);
        fs::rename(p, old, ec);
    }
    std::ofstream f(p, std::ios::app);
    if (!f) return;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char head[40]{};
    snprintf(head, sizeof(head), "%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    f << head << " [" << level << "] " << msg << '\n';
}

// ------------------------------------------------------------------ 已处理记录（持久化）

static void LoadSeen() {
    std::error_code ec;
    fs::path p = fs::path(g_cfg.selfDir) / "seen.txt";
    if (!fs::exists(p, ec)) { g_baseline = true; return; }
    std::ifstream f(p);
    std::string line;
    std::lock_guard<std::mutex> lk(g_mtx);
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();   // 兼容 CRLF：本构建的 getline 不剥 \r
        if (!line.empty()) g_seen.insert(Norm(U82W(line)));
    }
}

static void SaveSeen() {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (!g_seenDirty) return;
    fs::path p = fs::path(g_cfg.selfDir) / "seen.txt";
    fs::path tmp = p; tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);   // 二进制写 LF，格式不随 CRT 文本模式漂移
        if (!f) return;
        for (const auto& s : g_seen) f << W2U8(s) << '\n';
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);   // 先写临时文件再改名，避免写一半损坏
    g_seenDirty = false;
}

// ------------------------------------------------------------------ 过滤与主程序判定

// 这些 exe 永远不收录：卸载器、安装器、崩溃上报等
static bool IsExcludedName(const std::wstring& stem) {
    static const wchar_t* words[] = { L"uninstall", L"unins0", L"setup", L"install", L"update", L"vcredist", L"crashpad", L"msiexec", L"maye nano", nullptr };
    for (int i = 0; words[i]; ++i) if (ContainsI(stem, words[i])) return true;
    return false;
}

// 这些子目录不进入
static bool IsExcludedDir(const std::wstring& name) {
    static const wchar_t* names[] = { L"node_modules", L".git", L".svn", L".hg", L"__pycache__", L".vs", L".idea", L"cache", L"temp", L"tmp", L"bak", L"backup", L"lang", L"theme", L"$recycle.bin", L"system volume information", nullptr };
    for (int i = 0; names[i]; ++i) if (_wcsicmp(name.c_str(), names[i]) == 0) return true;
    return false;
}

static std::wstring FileDescription(const fs::path& exe) {
    std::wstring path = exe.wstring();
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!sz) return {};
    std::vector<char> buf(sz);
    if (!GetFileVersionInfoW(path.c_str(), 0, sz, buf.data())) return {};
    struct LANGCP { WORD lang; WORD cp; }* l = nullptr;
    UINT n = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&l), &n) || !n) return {};
    wchar_t sub[80]{};
    swprintf(sub, 80, L"\\StringFileInfo\\%04x%04x\\FileDescription", l[0].lang, l[0].cp);
    wchar_t* val = nullptr;
    UINT len = 0;
    if (VerQueryValueW(buf.data(), sub, reinterpret_cast<void**>(&val), &len) && val) return val;
    return {};
}

// 读 PE 头：是否为窗口程序（控制台程序得分较低）
static bool IsGuiApp(const fs::path& exe) {
    std::ifstream f(exe, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!f.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
    f.seekg(dos.e_lfanew);
    IMAGE_NT_HEADERS64 nt{};
    if (!f.read(reinterpret_cast<char*>(&nt), sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE) return false;
    return nt.OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_GUI;
}

// 同一目录下多个 exe 时，分高者为主程序
static int Score(const fs::path& exe, const std::wstring& dirName) {
    std::wstring stem = Lower(exe.stem().wstring());
    int s = 0;
    if (stem == dirName) s += 5;
    else if (!stem.empty() && !dirName.empty() && (dirName.rfind(stem, 0) == 0 || stem.rfind(dirName, 0) == 0)) s += 3;
    if (!FileDescription(exe).empty()) s += 2;
    if (IsGuiApp(exe)) s += 2;
    static const wchar_t* weak[] = { L"helper", L"crash", L"handler", L"service", L"agent", L"daemon", L"cli", L"console", L"tool", L"update", nullptr };
    for (int i = 0; weak[i]; ++i) if (stem.find(weak[i]) != std::wstring::npos) s -= 10;
    return s;
}

// ------------------------------------------------------------------ 工作线程：扫描与静止判定

static bool StopRequested() {
    return g_stop && WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0;
}

static bool Walk(const fs::path& dir, int depth, std::map<std::wstring, std::vector<fs::path>>& found) {
    if (StopRequested()) return false;                                // 随时可被"停用"打断
    if (depth > g_cfg.maxDepth) return true;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa)) continue;   // 出现又消失的临时文件
        if (fa.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;             // 跳过链接/联接点，避免循环
        if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (IsExcludedDir(p.filename().wstring())) continue;
            if (!Walk(p, depth + 1, found)) return false;
        }
        else if (HasExt(p, L".exe") && !IsExcludedName(p.stem().wstring())) {
            found[Norm(dir.wstring())].push_back(p);
        }
    }
    return true;
}

static void Scan() {
    std::map<std::wstring, std::vector<fs::path>> found;
    std::error_code ec;
    bool complete = !fs::exists(g_cfg.watchDir, ec) ? false : Walk(g_cfg.watchDir, 0, found);

    const bool force = g_forceAll.exchange(false);
    struct Job { std::wstring dir; std::vector<fs::path> exes; };
    std::vector<Job> jobs;

    {   // 锁内只做集合判断，不做文件读写，避免卡住主线程
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto& [dir, exes] : found) {
            if (dir.rfind(Norm(g_cfg.selfDir), 0) == 0) continue;        // 不收录插件自己的目录
            if (g_baseline) {                                           // 首次运行：现有 exe 只登记，不收录
                for (const auto& e : exes) { g_seen.insert(Norm(e.wstring())); g_seenDirty = true; }
                continue;
            }
            std::vector<fs::path> unseen;
            bool allSeen = !force;
            bool inPending = false;
            for (const auto& e : exes) {
                std::wstring key = Norm(e.wstring());
                if (!g_seen.count(key)) { allSeen = false; unseen.push_back(e); }   // 只收集未见过的 exe
                for (const auto& pd : g_pending) if (Norm(pd.exe) == key) inPending = true;
            }
            if (force) unseen = exes;                          // 菜单"收录现有软件"：全部参与
            if (allSeen || inPending || unseen.empty()) continue;
            jobs.push_back({ dir, unseen });
        }
        // 首次扫描若中途被打断（停用插件/软件退出），保留"首次运行"标记，下次从完整扫描重新建立底账，
        // 否则没扫到的现有 exe 会被当成新装软件收录
        if (g_baseline && complete) { g_baseline = false; Log("INFO", "first run: existing exe registered without importing: " + std::to_string(g_seen.size())); }
        else if (g_baseline) Log("INFO", "first run scan interrupted, will redo on next start");
    }

    for (auto& job : jobs) {
        if (StopRequested()) break;
        if (CateDecision(job.exes.front()).second) {                    // 命中 ignore 规则：只登记不收录
            std::lock_guard<std::mutex> lk(g_mtx);
            for (const auto& e : job.exes) { g_seen.insert(Norm(e.wstring())); g_seenDirty = true; }
            Log("INFO", "rule ignore, registered without importing: " + W2U8(job.dir));
            continue;
        }
        fs::path best = job.exes.front();                               // 同目录多个 exe：分高者为主程序
        int bestScore = -1000;
        for (const auto& e : job.exes) {
            int s = Score(e, fs::path(job.dir).filename().wstring());
            if (s > bestScore) { bestScore = s; best = e; }
        }
        std::error_code ec2;
        Pending pd;
        pd.exe = best.wstring();
        pd.size = fs::file_size(best, ec2);
        pd.firstSeen = GetTickCount64();
        std::lock_guard<std::mutex> lk(g_mtx);
        for (const auto& e : job.exes) if (Norm(e.wstring()) != Norm(best.wstring())) {
            g_seen.insert(Norm(e.wstring()));      // 同目录其余 exe 只记录不收录
        }
        g_pending.push_back(pd);
        g_seenDirty = true;
    }
}

static void ProcessPending() {
    ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lk(g_mtx);
    for (auto it = g_pending.begin(); it != g_pending.end();) {
        if (now - it->firstSeen < g_cfg.settleMs) { ++it; continue; }
        // 独占读打开：若仍有进程在写这个文件（解压未完成），这里会失败
        HANDLE h = CreateFileW(it->exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{};
            GetFileSizeEx(h, &sz);
            CloseHandle(h);
            if (sz.QuadPart > 0 && static_cast<unsigned long long>(sz.QuadPart) == it->size) {
                g_ready.push_back({ it->exe, 0 });
                Log("INFO", "candidate ready: " + W2U8(it->exe));
                g_seen.insert(Norm(it->exe));
                g_seenDirty = true;
                it = g_pending.erase(it);
                continue;
            }
            it->size = static_cast<unsigned long long>(sz.QuadPart);   // 大小还在变，重新计时
            it->firstSeen = now;
            ++it;
            continue;
        }
        std::error_code ec;
        if (now - it->firstSeen > 30 * 60 * 1000ULL || !fs::exists(it->exe, ec)) {  // 长期被占用或已删除：放弃
            g_seen.insert(Norm(it->exe));
            g_seenDirty = true;
            it = g_pending.erase(it);
            continue;
        }
        ++it;
    }
}

static bool IssueWatch(HANDLE hDir, OVERLAPPED& ov, std::vector<char>& buf) {
    ov.Internal = 0; ov.InternalHigh = 0; ov.Offset = 0; ov.OffsetHigh = 0;
    return ReadDirectoryChangesW(hDir, buf.data(), static_cast<DWORD>(buf.size()), TRUE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_CREATION,
        nullptr, &ov, nullptr) != 0;
}

static void WorkerMain() {
    HANDLE hDir = CreateFileW(g_cfg.watchDir.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (hDir == INVALID_HANDLE_VALUE) {
        hDir = nullptr;
        Log("WARN", "watch dir open failed, fallback to periodic scan: " + W2U8(g_cfg.watchDir));
    }
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED ov{};
    ov.hEvent = ev;
    std::vector<char> buf(64 * 1024);
    bool ioPending = hDir ? IssueWatch(hDir, ov, buf) : false;
    ULONGLONG lastScan = 0;
    std::wstring workerWatchDir = g_cfg.watchDir;   // 本 worker 实例正在监听的目录
    WorkState lastState = WorkState::OutOfWindow;   // 首轮必定打印一次当前工作态

    for (;;) {
        if (WaitForSingleObject(g_stop, 1000) == WAIT_OBJECT_0) break;
        if (RulesMtime() != g_rulesMtime.load()) LoadRules();   // rules.ini 被编辑：1 秒内热生效（含 [plugin] 段）

        // watch_dir 热切换：关闭旧句柄、打开新目录监听；新目录所有 exe 视为首次运行（登记不导入）
        if (Norm(g_cfg.watchDir) != Norm(workerWatchDir)) {
            if (hDir) {
                CancelIoEx(hDir, &ov);
                if (ioPending) { DWORD n = 0; GetOverlappedResult(hDir, &ov, &n, TRUE); }
                CloseHandle(hDir);
            }
            workerWatchDir = g_cfg.watchDir;
            hDir = CreateFileW(workerWatchDir.c_str(), FILE_LIST_DIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
            if (hDir == INVALID_HANDLE_VALUE) { hDir = nullptr; Log("WARN", "new watch dir open failed, fallback to periodic scan: " + W2U8(workerWatchDir)); }
            ioPending = hDir ? IssueWatch(hDir, ov, buf) : false;
            { std::lock_guard<std::mutex> lk(g_mtx); g_baseline = true; }   // 新目录视为首次运行，防止整树误导入
            g_dirty = true;
            Log("INFO", "watch dir switched to " + W2U8(workerWatchDir));
        }

        const WorkState state = CurrentWorkState(g_enabled.load(), CurrentWindowAllows());
        if (state != lastState) {
            Log("INFO", std::string("work state: ") + WorkStateLabel(state)
                + (state == WorkState::Active ? " (auto scan enabled)" : " (auto scan paused)"));
            lastState = state;
        }
        if (state != WorkState::Active) { lastScan = GetTickCount64(); continue; }   // 手动停用或时段外：暂停一切自动工作

        if (g_ctl.scanOnChange && ioPending && HasOverlappedIoCompleted(&ov)) {   // 目录有变化
            g_dirty = true;
            ioPending = IssueWatch(hDir, ov, buf);
        }
        ULONGLONG now = GetTickCount64();
        const bool intervalOn = g_ctl.scanIntervalMin > 0;
        const ULONGLONG interval = static_cast<ULONGLONG>(g_ctl.scanIntervalMin) * 60 * 1000ULL;
        if (g_scanNow.exchange(false) || (g_ctl.scanOnChange && g_dirty.exchange(false))
            || (intervalOn && now - lastScan > interval)) {
            Scan();
            lastScan = now;
        }
        ProcessPending();
        SaveSeen();
        { std::lock_guard<std::mutex> lk(g_mtx); if (!g_ready.empty() && g_enabled.load()) RequestFlush(); }
    }

    if (hDir) {
        CancelIoEx(hDir, &ov);
        if (ioPending) { DWORD n = 0; GetOverlappedResult(hDir, &ov, &n, TRUE); }
        CloseHandle(hDir);
    }
    CloseHandle(ev);
}

static void StartWorker() {
    if (g_thread.joinable()) return;    // 已在运行
    if (!g_stop) g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ResetEvent(g_stop);
    g_dirty = true;
    g_thread = std::thread(WorkerMain);
    Log("INFO", "worker started, watch=" + W2U8(g_cfg.watchDir));
}

static void StopWorker() {
    if (!g_thread.joinable()) return;
    SetEvent(g_stop);
    g_thread.join();
    Log("INFO", "worker stopped");
}

// ------------------------------------------------------------------ 主线程：把候选加入 Maye Nano

// 收集现有项目的"所在目录"，用于去重
static void CollectItemDirsOf(unsigned int idCate, unsigned int idFolder, int depth, Stems& dirs) {
    if (depth > 8) return;
    for (auto id : mn::item::GetList(idCate, idFolder)) {
        mn::item::ITEM* it = mn::item::Get(id);
        if (!it) continue;
        const unsigned int flags = it->flags;
        const std::string uri = it->uri ? it->uri : "";
        const unsigned int idItem = it->id;
        mn::item::Free(it);
        if (flags & mn::item::FLAGS::TypeFolder) { CollectItemDirsOf(idCate, idItem, depth + 1, dirs); continue; }
        if (uri.empty() || (flags & mn::item::FLAGS::TypeUrl)) continue;
        fs::path p = U82W(uri);
        if (p.is_absolute()) dirs[Norm(p.parent_path().wstring())].insert(Lower(p.stem().wstring()));
    }
}

static unsigned int ResolveCate(const std::wstring& cateName) {
    std::string u8cate = W2U8(cateName);
    for (auto id : mn::cate::GetList()) {
        mn::cate::CATE* c = mn::cate::Get(id);
        if (!c) continue;
        bool same = c->name && u8cate == c->name;
        mn::cate::Free(c);
        if (same) return id;
    }
    mn::cate::CATE c{};
    c.name = u8cate.c_str();
    return mn::cate::Add(c);
}

static void Requeue(const Ready& r) {
    std::lock_guard<std::mutex> lk(g_mtx);
    g_ready.push_back(r);
}

// 候选 exe 是否是某个已收录软件的子组件。
// 上级目录里"碰巧"有项目还不够（例如 06_Utilities_Portable 里直接放着某个单文件 exe，
// 它下面的每个新软件都会被误判）；必须同时满足"名字同属一个软件"且"主程序确实住在那个目录"：
//   a) 上级目录的项目主程序与上级目录同名（App\App.exe，其 bin\ 子目录是它的组件）；
//   b) 上级目录的项目主程序与候选 exe 同名（App\App.exe + App\current\App.exe）；
//   c) 上级目录名是主程序名加版本号（PDFelement13\ 下住着 PDFelement.exe，
//      其 CloudAI\AiCloudProxy.exe 是组件）。
// 所有规则都要求 parent\主程序.exe 真实存在——项目被移动/删除后不再拦新软件。
static std::wstring StripVerSuffix(std::wstring s) {
    while (!s.empty() && (iswdigit(s.back()) || towlower(s.back()) == L'v' || s.back() == L'.' || s.back() == L' ')) s.pop_back();
    return s;
}

static bool StemExeExists(const std::wstring& dir, const std::wstring& stem) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    return GetFileAttributesExW((dir + L"\\" + stem + L".exe").c_str(), GetFileExInfoStandard, &fa) != 0;
}

static bool UnderExistingSoftware(const fs::path& exe, const Stems& stems, std::wstring& hit) {
    const std::wstring root = Norm(g_cfg.watchDir);
    const std::wstring cand = Lower(exe.stem().wstring());
    std::wstring cur = Norm(exe.parent_path().wstring());
    for (int guard = 0; guard < 32; ++guard) {
        std::size_t pos = cur.find_last_of(L"\\/");
        if (pos == std::wstring::npos) break;
        std::wstring parent = cur.substr(0, pos);
        if (parent.empty() || parent == root) break;
        auto it = stems.find(parent);
        if (it != stems.end()) {
            std::size_t ppos = parent.find_last_of(L"\\/");
            std::wstring folderName = Lower(ppos == std::wstring::npos ? parent : parent.substr(ppos + 1));   // 上级目录自己的名字
            std::wstring stripped = StripVerSuffix(folderName);
            for (const auto& s : it->second) {
                bool nameMatch = (s == folderName || s == cand) || (!stripped.empty() && stripped == s);
                if (nameMatch && StemExeExists(parent, s)) { hit = parent + L" <- " + s; return true; }
            }
        }
        cur = parent;
    }
    return false;
}

static void Flush() {
    std::deque<Ready> batch;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        batch.swap(g_ready);
    }
    if (batch.empty()) return;
    if (!g_enabled.load()) {            // 停用期间不 AddItem；候选放回队列，重新启用后继续处理
        for (auto it = batch.rbegin(); it != batch.rend(); ++it) Requeue(*it);
        return;
    }

    static bool inFlush = false;        // AddItem 会触发事件，防止重入
    if (inFlush) { for (auto it = batch.rbegin(); it != batch.rend(); ++it) Requeue(*it); return; }
    inFlush = true;
    struct Guard { ~Guard() { inFlush = false; } } guard;

    Stems stems = g_addedDirs;
    for (auto idCate : mn::cate::GetList()) CollectItemDirsOf(idCate, 0, 0, stems);

    int added = 0, skipped = 0, failed = 0;
    for (auto& r : batch) {
        fs::path exe(r.exe);
        std::wstring dir = Norm(exe.parent_path().wstring());
        std::wstring name = FileDescription(exe);
        if (name.empty()) name = exe.stem().wstring();

        // 同一路径已是现有项目才跳过。不能按"目录里已有项目"来跳过：分组文件夹（如 01_System_Tools）
        // 里本来就并排放着多个单文件 exe，按目录判会把后来放进去的全部吞掉
        const std::wstring cand = Lower(exe.stem().wstring());
        auto dit = stems.find(dir);
        if (dit != stems.end() && dit->second.count(cand)) {
            skipped++;
            Log("INFO", "skip, already an item: " + W2U8(exe.wstring()));
            continue;
        }
        std::wstring hit;
        if (UnderExistingSoftware(exe, stems, hit)) {                                     // 是某个已收录软件的子组件，不单列
            skipped++;
            Log("INFO", "skip, sub component of " + W2U8(hit) + ": " + W2U8(exe.wstring()));
            continue;
        }
        auto [cateName, ruleIgnore] = CateDecision(exe);              // 分组规则决定去向
        if (ruleIgnore) {
            skipped++;
            Log("INFO", "rule ignore: " + W2U8(exe.wstring()));
            continue;
        }
        unsigned int idCate = ResolveCate(cateName);
        if (!idCate) { r.attempts++; if (r.attempts < 3) Requeue(r); else Log("ERROR", "resolve category failed"); continue; }

        std::string u8exe = W2U8(exe.wstring());
        std::string u8dir = W2U8(exe.parent_path().wstring());
        std::string u8name = W2U8(name);
        std::string remark = "auto launch";
        mn::item::ITEM it{};
        it.idCate = idCate;
        it.name = u8name.c_str();
        it.uri = u8exe.c_str();
        it.dir = u8dir.c_str();
        it.t = remark.c_str();
        unsigned int idItem = mn::item::Add(it);

        if (idItem) {
            stems[dir].insert(Lower(exe.stem().wstring()));
            g_addedDirs[dir].insert(Lower(exe.stem().wstring()));
            added++;
            if (g_cfg.notify) mn::message::Success((std::string("\xE5\xB7\xB2\xE6\x94\xB6\xE5\xBD\x95\xE5\x88\xB0\xE3\x80\x8C") + W2U8(cateName) + "\xE3\x80\x8D").c_str(), u8name.c_str());   // 已收录到「…」
        }
        else {
            r.attempts++;
            if (r.attempts < 3) Requeue(r);
            else { failed++; Log("ERROR", "AddItem failed after 3 tries: " + u8exe); }
        }
    }
    Log("INFO", "flush: added=" + std::to_string(added) + " skipped=" + std::to_string(skipped) + " failed=" + std::to_string(failed));
}

// ------------------------------------------------------------------ 菜单

enum { MENU_SCAN = 1, MENU_TOGGLE = 2, MENU_LOG = 3, MENU_IMPORT = 4, MENU_RULES = 5 };

static void OnMenuItem(mn::menu::type, mn::menu::ITEM* item, void*) {
    if (!item) return;
    switch (item->idMenu) {
    case MENU_SCAN:  g_scanNow = true; break;
    case MENU_IMPORT: g_forceAll = true; g_scanNow = true; break;
    case MENU_TOGGLE:
        g_enabled = !g_enabled;
        WritePrivateProfileStringW(L"plugin", L"enabled", g_enabled.load() ? L"1" : L"0", RulesPath().c_str());
        g_rulesMtime.store(RulesMtime());      // 自己写的值不必再触发一轮热重载
        Log("INFO", std::string("plugin ") + (g_enabled.load() ? "enabled" : "disabled") + " by menu (saved to rules.ini)");
        break;
    case MENU_LOG: {
        const INT_PTR r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", g_cfg.selfDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (r <= 32) Log("ERROR", "open log dir failed, shell result=" + std::to_string(r) + " dir=" + W2U8(g_cfg.selfDir));
        break;
    }
    case MENU_RULES: {
        std::error_code ec;
        if (!fs::exists(RulesPath(), ec)) WriteDefaultRules();       // 先生成模板再打开
        // Windows 11 上裸 "notepad.exe" 会命中 WindowsApps 的 MSIX 占位符，弹出「无法找到…」；
        // 用 System32 下真实 Win32 记事本的绝对路径，并把文件路径加引号传参
        wchar_t sysdir[MAX_PATH]{};
        const UINT n = GetSystemDirectoryW(sysdir, MAX_PATH);
        const std::wstring exe = (n && n < MAX_PATH) ? (std::wstring(sysdir) + L"\\notepad.exe") : L"C:\\Windows\\System32\\notepad.exe";
        const std::wstring target = RulesPath();
        const std::wstring params = L"\"" + target + L"\"";
        const INT_PTR r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe.c_str(), params.c_str(), nullptr, SW_SHOWNORMAL));
        if (r <= 32) Log("ERROR", "open rules.ini failed, shell result=" + std::to_string(r) + " exe=" + W2U8(exe) + " file=" + W2U8(target));
        else Log("INFO", "rules.ini opened: " + W2U8(target));
        break;
    }
    default: break;
    }
}

static bool OnMenuCreate(bool isCleanup, mn::menu::type type, void*, mn::menu::LIST* list) {
    static std::vector<mn::menu::ITEM> items;
    if (isCleanup) { items.clear(); return false; }      // 菜单关闭后释放本次数据
    if (type != mn::menu::type::ItemBlankArea) return false;   // 只加到"项目列表空白处右键菜单"

    mn::menu::ITEM scan{};  scan.idMenu = MENU_SCAN;  scan.name = "\xE8\x87\xAA\xE5\x8A\xA8\xE6\x94\xB6\xE5\xBD\x95\xEF\xBC\x9A\xE7\xAB\x8B\xE5\x8D\xB3\xE6\x89\xAB\xE6\x8F\x8F"; scan.fn = OnMenuItem;   // 自动收录：立即扫描
    mn::menu::ITEM imp{};   imp.idMenu = MENU_IMPORT; imp.name = "\xE8\x87\xAA\xE5\x8A\xA8\xE6\x94\xB6\xE5\xBD\x95\xEF\xBC\x9A\xE6\x94\xB6\xE5\xBD\x95\xE7\x8E\xB0\xE6\x9C\x89\xE8\xBD\xAF\xE4\xBB\xB6"; imp.fn = OnMenuItem;   // 自动收录：收录现有软件
    mn::menu::ITEM tog{};   tog.idMenu = MENU_TOGGLE; tog.name = "\xE8\x87\xAA\xE5\x8A\xA8\xE6\x94\xB6\xE5\xBD\x95\xEF\xBC\x9A\xE5\x90\xAF\xE7\x94\xA8"; tog.selected = g_enabled; tog.fn = OnMenuItem;   // 自动收录：启用
    mn::menu::ITEM log{};   log.idMenu = MENU_LOG;   log.name = "\xE8\x87\xAA\xE5\x8A\xA8\xE6\x94\xB6\xE5\xBD\x95\xEF\xBC\x9A\xE6\x89\x93\xE5\xBC\x80\xE6\x97\xA5\xE5\xBF\x97\xE7\x9B\xAE\xE5\xBD\x95"; log.fn = OnMenuItem;   // 自动收录：打开日志目录
    mn::menu::ITEM rul{};   rul.idMenu = MENU_RULES; rul.name = "\xE8\x87\xAA\xE5\x8A\xA8\xE6\x94\xB6\xE5\xBD\x95\xEF\xBC\x9A\xE7\xBC\x96\xE8\xBE\x91\xE5\x88\x86\xE7\xBB\x84\xE8\xA7\x84\xE5\x88\x99"; rul.fn = OnMenuItem;   // 自动收录：编辑分组规则

    items.clear();
    items.push_back(scan);
    items.push_back(imp);
    items.push_back(tog);
    items.push_back(log);
    items.push_back(rul);
    list->items = items.data();
    list->count = static_cast<unsigned int>(items.size());
    return true;
}

// ------------------------------------------------------------------ 事件回调（全部在主线程）

static void OnEnable()  { StartWorker(); }
static void OnDisable() { StopWorker(); }
static void FlushFrom(const char* why) {
    size_t ready, pending;
    { std::lock_guard<std::mutex> lk(g_mtx); ready = g_ready.size(); pending = g_pending.size(); }
    if (ready || pending) Log("INFO", std::string("flush trigger [") + why + "] ready=" + std::to_string(ready) + " pending=" + std::to_string(pending));
    Flush();
}

static LRESULT CALLBACK MainThreadHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && g_hwndMain) {
        const MSG* m = reinterpret_cast<const MSG*>(lParam);
        if (m && m->hwnd == g_hwndMain && m->message == WM_MN_FLUSH) {
            g_flushPosted = false;
            FlushFrom("message");
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

static void InstallMainThreadHook() {
    g_hwndMain = static_cast<HWND>(mn::api::GetHwndMain());
    if (!g_hwndMain) return;        // 主窗口尚未创建：稍后在主线程事件里重试
    const DWORD tid = GetWindowThreadProcessId(g_hwndMain, nullptr);
    HMODULE self = nullptr;
    if (!tid || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<LPCWSTR>(&MainThreadHook), &self)) {
        g_hwndMain = nullptr;
        return;
    }
    g_hook = SetWindowsHookExW(WH_GETMESSAGE, MainThreadHook, self, tid);
}

// 主窗口在插件加载之后才创建，所以加载时往往拿不到句柄；在之后的每个主线程事件里重试，直到成功
static void EnsureMainThreadHook() {
    static bool failedLogged = false;
    if (g_hook) return;
    InstallMainThreadHook();
    if (!g_hook) {
        if (!failedLogged) { Log("WARN", "main thread hook not yet available, will retry on next main-thread event"); failedLogged = true; }
        return;
    }
    failedLogged = false;
    FlushFrom("hook installed");      // 通知通道刚接通：把此前积压的候选处理掉
}
static void RequestFlush() {
    if (!g_hook || !g_hwndMain) return;
    bool expected = false;
    if (!g_flushPosted.compare_exchange_strong(expected, true)) return;   // 已有一条在排队
    if (!PostMessageW(g_hwndMain, WM_MN_FLUSH, 0, 0)) g_flushPosted = false;
}
static void OnMainShow() { EnsureMainThreadHook(); FlushFrom("main show"); }
static void OnMainFocus() { EnsureMainThreadHook(); FlushFrom("main focus"); }
static bool OnMenuBeforeOpen(mn::menu::type, void*, long, long) { EnsureMainThreadHook(); FlushFrom("menu open"); return true; }
static void OnLoadComplete() { EnsureMainThreadHook(); FlushFrom("load complete"); }

static void OnLoad() {
    LoadConfig();
    LoadRules();     // 分组规则（不存在则生成默认模板）
    LoadSeen();
    Log("INFO", "plugin load, MayeNano " + mn::api::GetVersionString());

    mn::event::Subscribe(mn::event::type::Plugin_Enable,   OnEnable);
    mn::event::Subscribe(mn::event::type::Plugin_Disable,  OnDisable);
    mn::event::Subscribe(mn::event::type::Plugin_LoadComplete, OnLoadComplete);
    mn::event::Subscribe(mn::event::type::WinMain_Show,    OnMainShow);
    mn::event::Subscribe(mn::event::type::WinMain_SetFocus, OnMainFocus);
    mn::event::Subscribe(mn::event::type::Menu_BeforeOpen, OnMenuBeforeOpen);
    mn::event::Subscribe(mn::event::type::Menu_Create,      OnMenuCreate);
    EnsureMainThreadHook();

    StartWorker();
}

static void OnDestroy() {
    StopWorker();
    SaveSeen();
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    mn::event::UnsubscribeAll();
}

// ------------------------------------------------------------------ 入口

// 此函数只用于接入 SDK 并返回插件信息，不做其他事（SDK 要求）
MN_PLUGIN_EXPORT mn::PLUGIN_INFO _MN_PLUGIN_INFO(void* fn, void* ctx) {
    mn::_MN_API_FN = reinterpret_cast<mn::PFN_API>(fn);
    mn::_MN_CTX = ctx;

    mn::PLUGIN_INFO info{};
    info.sdk_version = MN_SDK_VERSION;
    info.name = "AutoLaunch";
    info.description = "\xE7\x9B\x91\xE5\x90\xAC\xE7\x9B\xAE\xE5\xBD\x95\xEF\xBC\x8C\xE8\x87\xAA\xE5\x8A\xA8\xE6\x94\xB6\xE5\xBD\x95\xE6\x96\xB0\xE8\xA7\xA3\xE5\x8E\x8B\xE6\x88\x96\xE5\xAE\x89\xE8\xA3\x85\xE7\x9A\x84 exe";   // 监听目录，自动收录新解压或安装的 exe
    info.version = "0.3.3.0";
    info.author = "YG";
    info.fnLoad = OnLoad;
    info.fnDestroy = OnDestroy;
    return info;
}
