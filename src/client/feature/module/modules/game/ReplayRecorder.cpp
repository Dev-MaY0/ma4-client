#include "pch.h"
#include "ReplayRecorder.h"
#include "client/Ma4.h"
#include "client/event/events/KeyUpdateEvent.h"
#include "client/event/events/TickEvent.h"
#include "client/misc/PacketReplay.h"

ReplayRecorder::ReplayRecorder()
    : Module("Replay", LocalizeString::get("client.module.replay.name"), LocalizeString::get("client.module.replay.desc"),
             GAME, nokeybind) {
    addSetting("recordKey", LocalizeString::get("client.module.replay.recordKey.name"),
               LocalizeString::get("client.module.replay.recordKey.desc"), recordKey);
    addSetting("markerKey", LocalizeString::get("client.module.replay.markerKey.name"),
               LocalizeString::get("client.module.replay.markerKey.desc"), markerKey);
    auto maxSetting = addSliderSetting("maxMinutes", LocalizeString::get("client.module.replay.maxMinutes.name"),
                                       LocalizeString::get("client.module.replay.maxMinutes.desc"), maxMinutes,
                                       FloatValue(1.f), FloatValue(30.f), FloatValue(1.f));
    maxSetting->callback = [this](Setting&) {
        applyConfig();
    };
    addSetting("autoRecord", LocalizeString::get("client.module.replay.autoRecord.name"),
               LocalizeString::get("client.module.replay.autoRecord.desc"), autoRecord);

    listen<KeyUpdateEvent>((EventListenerFunc)&ReplayRecorder::onKey);
    listen<TickEvent>((EventListenerFunc)&ReplayRecorder::onTick);
    applyConfig();
}

void ReplayRecorder::afterLoadConfig() {
    applyConfig();
}

void ReplayRecorder::applyConfig() {
    PacketReplay::config().maxMinutes = std::clamp(std::get<FloatValue>(maxMinutes).value, 1.f, 30.f);
}

void ReplayRecorder::onKey(Event& evG) {
    auto& ev = reinterpret_cast<KeyUpdateEvent&>(evG);
    if (!ev.isDown() || ev.inUI()) return;

    int key = ev.getKey();
    if (key != 0 && key == std::get<KeyValue>(recordKey).value) {
        applyConfig();
        PacketReplay::toggleRecording();
    } else if (key != 0 && key == std::get<KeyValue>(markerKey).value) {
        PacketReplay::addMarker();
    }
}

void ReplayRecorder::onTick(Event&) {
    if (!std::get<BoolValue>(autoRecord).value) return;
    if (!PacketReplay::isRecording()) {
        applyConfig();
        PacketReplay::startRecording();
    }
}
