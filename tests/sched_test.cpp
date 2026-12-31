// 单测：ParseHHMM + InWindow（时段判定，含跨午夜）——代码从 p_autolaunch.cpp 提取
#include <windows.h>
#include <string>
#include <cwchar>
#include <cstdio>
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
static int fails = 0;
static void C(const wchar_t* label, bool got, bool expect) {
    wprintf(L"%ls %-36ls -> %ls\n", got == expect ? L"OK  " : L"FAIL", label, got ? L"true" : L"false");
    if (got != expect) fails++;
}
int main() {
    C(L"p1 解析 09:30", ParseHHMM(L"09:30") == 570, true);
    C(L"p2 解析 22:00", ParseHHMM(L"22:00") == 1320, true);
    C(L"p3 解析 00:00", ParseHHMM(L"00:00") == 0, true);
    C(L"p4 拒绝 24:00", ParseHHMM(L"24:00") == -1, true);
    C(L"p5 拒绝 09:70", ParseHHMM(L"09:70") == -1, true);
    C(L"p6 拒绝 无冒号", ParseHHMM(L"0930") == -1, true);
    C(L"p7 拒绝 空", ParseHHMM(L"") == -1, true);
    C(L"w1 白天窗口命中", InWindow(600, 540, 1320), true);
    C(L"w2 窗口外", InWindow(500, 540, 1320), false);
    C(L"w3 边界 start", InWindow(540, 540, 1320), true);
    C(L"w4 边界 end 不含", InWindow(1320, 540, 1320), false);
    C(L"w5 跨午夜:23点在22-08", InWindow(1380, 1320, 480), true);
    C(L"w6 跨午夜:5点在22-08", InWindow(300, 1320, 480), true);
    C(L"w7 跨午夜:12点不在", InWindow(720, 1320, 480), false);
    C(L"w8 相等视为全天", InWindow(777, 540, 540), true);
    wprintf(L"fails=%d\n", fails);
    return fails;
}
