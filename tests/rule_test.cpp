// 规则单测：MatchRule（含 name 条件）+ LoadRulesImpl（编号不连续/ignore/enabled）
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>
#include <utility>
#include <cwctype>
#include <cwchar>
#include <cstdio>

namespace fs = std::filesystem;
static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

// 路径键：统一小写，去掉末尾的反斜杠（盘符根目录除外）
static std::wstring Norm(std::wstring p) {
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    return Lower(p);
}
struct FakeCfg { std::wstring selfDir; } g_cfg_stub;
#define g_cfg g_cfg_stub
// 分组规则：自上而下匹配，命中第一条生效；未命中走默认分类
struct Rule {
    int          id;        // ini 里的编号（rule.N 的 N），仅用于日志展示
    std::wstring path;      // 匹配条件①：相对监听目录的文件夹前缀（空 = 不限文件夹）
    std::wstring name;      // 匹配条件②：exe 文件名包含的关键字（空 = 不限文件名）
    std::wstring cate;      // 触发动作：收录到哪个分类
    bool         ignore;    // 触发动作：true = 忽略（只登记不再收录）
    bool         enabled;   // 0 = 停用，不参与匹配
};
static std::wstring RulesPath() { return fs::path(g_cfg.selfDir) / L"rules.ini"; }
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
#undef g_cfg

static int fails = 0;
static void Check(const wchar_t* label, bool got, bool expect) {
    wprintf(L"%ls %-40ls -> %ls\n", got == expect ? L"OK  " : L"FAIL", label, got ? L"true" : L"false");
    if (got != expect) fails++;
}
int main() {
    std::vector<Rule> rules;
    rules.push_back({ 1, L"01_system_tools", L"",          L"系统工具", false, true });
    rules.push_back({ 2, L"02_development",  L"",          L"开发",     false, false });
    rules.push_back({ 3, L"03_design_creative", L"",       L"",         false, true });
    rules.push_back({ 4, L"04_productivity", L"cc-switch", L"切换工具", false, true });
    rules.push_back({ 5, L"04_productivity\\skills", L"",  L"",         true,  true });
    rules.push_back({ 6, L"",                L"unins",     L"",         true,  true });
    std::wstring def = L"新装";

    Check(L"m1 精确匹配分组",       MatchRule(L"01_system_tools", L"any", rules) == &rules[0], true);
    Check(L"m2 分组下子路径",       MatchRule(L"01_system_tools\\totalcmd", L"any", rules) == &rules[0], true);
    Check(L"m3 无关分组返回空",      MatchRule(L"06_utilities_portable", L"any", rules) == nullptr, true);
    Check(L"m4 disabled 规则跳过",   MatchRule(L"02_development\\app", L"any", rules) == nullptr, true);
    Check(L"m5 cate 空规则仍命中",   MatchRule(L"03_design_creative\\x", L"any", rules) == &rules[2], true);
    Check(L"m6 name 条件命中",      MatchRule(L"04_productivity", L"cc-switch.exe-stem", rules) == &rules[3], true);
    Check(L"m7 name 不匹配则跳过",   MatchRule(L"04_productivity", L"other-app", rules) == nullptr, true);
    Check(L"m8 name+path 同时满足",  MatchRule(L"04_productivity\\skills", L"other", rules) == &rules[4], true);
    Check(L"m9 优先级:前面规则先中",  MatchRule(L"04_productivity\\skills", L"cc-switch", rules) == &rules[3], true);
    Check(L"m10 空 path 规则按 name", MatchRule(L"07_anything", L"my-uninstaller", rules) == &rules[5], true);
    Check(L"m11 空 path name 不中",  MatchRule(L"07_anything", L"cleanapp", rules) == nullptr, true);
    Check(L"m12 前缀不完整不匹配",   MatchRule(L"01_system_toolsx", L"any", rules) == nullptr, true);

    // LoadRulesImpl：编号不连续（删中间规则）+ name 字段 + ignore/enabled
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    fs::path dir = fs::path(tmp) / L"mn_rules_test";
    fs::create_directories(dir);
    g_cfg_stub.selfDir = dir.wstring();
    fs::path ini = dir / L"rules.ini";
    WritePrivateProfileStringW(L"default", L"cate", L"新装", ini.c_str());
    WritePrivateProfileStringW(L"rule.1", L"path", L"06_Utilities_Portable", ini.c_str());
    WritePrivateProfileStringW(L"rule.1", L"cate", L"实用工具", ini.c_str());
    // rule.2 被删除（不存在）
    WritePrivateProfileStringW(L"rule.3", L"path", L"05_Network_Security", ini.c_str());
    WritePrivateProfileStringW(L"rule.3", L"action", L"ignore", ini.c_str());
    WritePrivateProfileStringW(L"rule.3", L"enabled", L"0", ini.c_str());
    WritePrivateProfileStringW(L"rule.4", L"name", L"cc-switch", ini.c_str());
    WritePrivateProfileStringW(L"rule.4", L"cate", L"切换工具", ini.c_str());

    std::vector<Rule> parsed; std::wstring parsedDef;
    Check(L"i1 编号不连续也能解析", LoadRulesImpl(parsed, parsedDef), true);
    Check(L"i2 规则条数(跳过空段)", parsed.size() == 3, true);
    Check(L"i3 编号保持原值", parsed.size() == 3 && parsed[1].id == 3 && parsed[2].id == 4, true);
    Check(L"i4 rule.1 cate", !parsed.empty() && parsed[0].cate == L"实用工具", true);
    Check(L"i5 rule.3 ignore+disabled", parsed.size() == 3 && parsed[1].ignore && !parsed[1].enabled, true);
    Check(L"i6 rule.4 name 条件", parsed.size() == 3 && parsed[2].name == L"cc-switch", true);
    Check(L"i7 rule.4 path 空不限文件夹", parsed.size() == 3 && parsed[2].path.empty(), true);
    Check(L"i8 rule.3 cate 回退 default", parsed.size() == 3 && parsed[1].cate == L"新装", true);

    // [default] 缺失 -> invalid
    fs::path dir2 = fs::path(tmp) / L"mn_rules_test2";
    fs::create_directories(dir2);
    g_cfg_stub.selfDir = dir2.wstring();
    WritePrivateProfileStringW(L"rule.1", L"path", L"x", (dir2 / L"rules.ini").c_str());
    std::vector<Rule> p2; std::wstring d2;
    Check(L"i9 缺 default 判无效", !LoadRulesImpl(p2, d2), true);

    // 垃圾段（path/name 全空）被忽略
    fs::path dir3 = fs::path(tmp) / L"mn_rules_test3";
    fs::create_directories(dir3);
    g_cfg_stub.selfDir = dir3.wstring();
    WritePrivateProfileStringW(L"default", L"cate", L"新装", (dir3 / L"rules.ini").c_str());
    WritePrivateProfileStringW(L"rule.1", L"cate", L"幽灵", (dir3 / L"rules.ini").c_str());
    std::vector<Rule> p3; std::wstring d3;
    LoadRulesImpl(p3, d3);
    Check(L"i10 空 path+name 段忽略", p3.empty(), true);

    fs::remove_all(dir); fs::remove_all(dir2); fs::remove_all(dir3);
    wprintf(L"fails=%d\n", fails);
    return fails;
}
