#include "pch.h"
#include "Eventing.h"
#include "client/Ma4.h"

Eventing& Eventing::get() {
    return Ma4::getEventing();
}

namespace {
    struct Fault {
        unsigned long code = 0;
        const void* address = nullptr;
    };

    int faultFilter(EXCEPTION_POINTERS* ep, Fault* out) {
        const DWORD code = ep->ExceptionRecord->ExceptionCode;
        switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_DATATYPE_MISALIGNMENT:
            out->code = code;
            out->address = ep->ExceptionRecord->ExceptionAddress;
            return EXCEPTION_EXECUTE_HANDLER;
        default:
            return EXCEPTION_CONTINUE_SEARCH; // C++ exceptions are caught by the caller, debugger events are not ours
        }
    }

    bool sehCall(Listener* listener, EventListenerFunc fn, Event& ev, Fault* out) {
        __try {
            (listener->*fn)(ev);
            return true;
        } __except (faultFilter(GetExceptionInformation(), out)) {
            return false;
        }
    }
}

bool Eventing::invokeIsolated(Listener* listener, EventListenerFunc fn, Event& ev) {
    Fault fault;
    try {
        if (sehCall(listener, fn, ev, &fault)) return true;
    } catch (...) {
        fault.code = 0xE06D7363; // a C++ exception (bad_alloc, out_of_range ...) escaped the handler
        fault.address = nullptr;
    }
    listener->onListenerFault(fault.code, fault.address);
    return false;
}
