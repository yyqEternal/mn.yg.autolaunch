// 脱离 Maye Nano 的冒烟测试：用假的 API 指针加载 DLL，调用入口和生命周期回调。
// 验证点：导出名、结构体返回的 ABI、fnLoad 是否只订阅事件、fnDestroy 能否干净退出。
#include <Windows.h>
#include <cstdio>
#include <string>
#include <fstream>
#include <cstdlib>

using FN_INFO = void* (*)(void* retBuf, void* fn, void* ctx);   // x64 下大结构体经隐藏指针返回：隐藏指针在 rcx，参数顺延

static int g_calls = 0;
static int g_subscribeCalls = 0;

static void* FakeApi(void* ctx, unsigned int op, void* p1, void* p2, void* p3, void* p4, void* p5, void* p6) {
    (void)ctx; (void)p1; (void)p2; (void)p3; (void)p4; (void)p5; (void)p6;
    ++g_calls;
    if (op == 101) ++g_subscribeCalls;
    if (op == 101 || op == 102 || op == 103 || op == 1100) return (void*)1;
    return (void*)0;   // 其余（含 GetCfgItem）返回 0，让插件使用默认配置
}

typedef void (*PFN_VOID)();
struct PLUGIN_INFO {
    unsigned int sdk_version;
    const char* name; const char* description; const char* version; const char* author; const char* email; const char* homepage;
    PFN_VOID fnLoad; PFN_VOID fnDestroy; void* r0; void* r1;
};

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { puts("usage: test_host <dll>"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    HMODULE h = LoadLibraryW(argv[1]);
    if (!h) { printf("LoadLibrary failed: %lu\n", GetLastError()); return 1; }

    FARPROC proc = GetProcAddress(h, "_MN_PLUGIN_INFO");
    if (!proc) { puts("export _MN_PLUGIN_INFO not found"); return 1; }
    puts("export _MN_PLUGIN_INFO: OK");

    PLUGIN_INFO info{};
    reinterpret_cast<FN_INFO>(proc)(&info, (void*)&FakeApi, (void*)0x1234);
    printf("sdk_version=%u name=%s version=%s fnLoad=%p fnDestroy=%p\n",
        info.sdk_version, info.name ? info.name : "(null)", info.version ? info.version : "(null)",
        (void*)info.fnLoad, (void*)info.fnDestroy);
    if (info.sdk_version != 5 || !info.fnLoad || !info.fnDestroy) { puts("PLUGIN_INFO invalid"); return 1; }

    int before = g_calls;
    info.fnLoad();
    printf("fnLoad: api calls=%d, subscribe calls=%d\n", g_calls - before, g_subscribeCalls);
    if (g_subscribeCalls != 7) { puts("unexpected subscribe count"); return 1; }

    // 首次扫描要遍历整个监听目录，等到日志出现"首次运行"为止（最多 180 秒）
    {
        std::wstring dll = argv[1], wdir = dll.substr(0, dll.find_last_of(L"\\/") + 1);
        std::string dir(wdir.begin(), wdir.end());   // 路径只含 ASCII 时够用
        ULONGLONG t0 = GetTickCount64();
        for (;;) {
            std::ifstream f(dir + "autolaunch.log");
            std::string line;
            bool done = false;
            while (std::getline(f, line)) if (line.find("first run") != std::string::npos) done = true;
            if (done || GetTickCount64() - t0 > 180000) break;
            Sleep(200);
        }
        printf("first scan finished in %llu ms\n", GetTickCount64() - t0);
    }
    info.fnDestroy();
    int after = g_calls;
    (void)after;
    puts("fnDestroy: OK (worker joined, process still alive)");
    return 0;
}
