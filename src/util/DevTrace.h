#pragma once
// Developer call tracer for the module soak (only active with %LOCALAPPDATA%\ma4\modules-all.flag): logs "enter" / "leave" of
// the first few calls of an instrumented function so the last line before a crash names the function that never returned.
#include <atomic>
#include "mc/Layout.h"
#include "util/Logger.h"

struct DevTraceLeave {
    const char* label;
    explicit DevTraceLeave(const char* l)
        : label(l) {}
    ~DevTraceLeave() {
        if (label) Logger::Info("TRACE leave {}", label);
    }
};

#define DEV_TRACE(label)                                                                                              \
    static std::atomic<int> devTraceCount_ { 0 };                                                                     \
    const bool devTraceOn_ = SDK::layout::devMode() && devTraceCount_.fetch_add(1) < 3;                               \
    if (devTraceOn_) Logger::Info("TRACE enter {}", label);                                                          \
    DevTraceLeave devTraceLeave_ { devTraceOn_ ? label : nullptr }
