// 工作态单测：与 src/p_autolaunch.cpp 的 CurrentWorkState / WorkStateLabel 保持同步
#include <cstdio>
#include <string>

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

static int fails = 0;
static void Check(const char* id, const char* desc, bool ok) {
    if (!ok) ++fails;
    printf("%s %-34s -> %s\n", ok ? "OK  " : "FAIL", id, ok ? "true" : "false");
    (void)desc;
}

int main() {
    Check("s1", "enabled + in window", CurrentWorkState(true, true) == WorkState::Active);
    Check("s2", "disabled + in window", CurrentWorkState(false, true) == WorkState::Disabled);
    Check("s3", "enabled + out of window", CurrentWorkState(true, false) == WorkState::OutOfWindow);
    Check("s4", "disabled + out of window (priority)", CurrentWorkState(false, false) == WorkState::Disabled);
    Check("s5", "labels", std::string(WorkStateLabel(WorkState::Active)) == "active"
          && std::string(WorkStateLabel(WorkState::Disabled)) == "disabled"
          && std::string(WorkStateLabel(WorkState::OutOfWindow)) == "out of window");
    Check("s6", "state change detection", CurrentWorkState(true, false) != CurrentWorkState(true, true));
    printf("fails=%d\n", fails);
    return fails ? 1 : 0;
}
