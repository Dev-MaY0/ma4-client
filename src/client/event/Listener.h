#pragma once

#include <cstdint>

// Abstract class
class Listener {
public:
    Listener() = default;
    virtual ~Listener() = default;

    virtual bool shouldListen() { return true; }
    virtual bool shouldListenToEvent(uint32_t) { return true; }

    /// true = a crash (access violation, C++ exception) inside one of this listener's event handlers is caught by
    /// Eventing::dispatch and reported through onListenerFault instead of taking the game down. Modules do this: they read game
    /// memory at offsets that move with game updates.
    virtual bool isolateFaults() const { return false; }
    virtual void onListenerFault(unsigned long /*exceptionCode*/, const void* /*address*/) {}
};
