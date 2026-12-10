#include "RemoteConnectorComposite.h"
#include "PacketSender.h"
#include "mc/common/client/game/ClientInstance.h"

SDK::RemoteConnectorComposite* SDK::RemoteConnectorComposite::get() {
    auto* clientInstance = ClientInstance::get();
    if (!clientInstance || !clientInstance->packetSender || !clientInstance->packetSender->networkSystem) {
        return nullptr;
    }

    return clientInstance->packetSender->networkSystem->remoteConnector;
}

SDK::RemoteConnector* SDK::RemoteConnectorComposite::getActiveConnector() {
    auto* ownerControlBlock = hat::member_at<uint8_t*>(this, 0x78);
    auto* networkSessionOwner = hat::member_at<void*>(this, 0x88);
    if (!ownerControlBlock || !*ownerControlBlock || !networkSessionOwner) {
        return nullptr;
    }

    auto* sessionInfo = hat::member_at<void*>(networkSessionOwner, 0x18);
    const bool usesNetherNet = sessionInfo && hat::member_at<int>(sessionInfo, 0x18) == 2;
    return usesNetherNet ? static_cast<RemoteConnector*>(netherNetConnector)
                         : static_cast<RemoteConnector*>(rakNetConnector);
}

namespace {
    // A std::string header at `base` is plausible when its size / capacity pair is (cap >= 15, size <= cap, cap not absurd)
    bool plausibleString(const void* base) {
        __try {
            const auto* raw = static_cast<const uint8_t*>(base);
            const uint64_t size = *reinterpret_cast<const uint64_t*>(raw + 0x10);
            const uint64_t cap = *reinterpret_cast<const uint64_t*>(raw + 0x18);
            return cap >= 15 && cap < 0x10000 && size <= cap;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
}

SDK::Social::GameConnectionInfo* SDK::RemoteConnectorComposite::getConnectionInfo() {
    auto* composite = get();
    if (!composite) return nullptr;

    auto* connector = composite->getActiveConnector();
    if (!connector) return nullptr;
    auto* info = connector->getConnectedGameInfo();
    if (!info) return nullptr;
    if (!layout::gen70) return info;

    // 1.26.70: only the NetherNet connector is checked (singleplayer): its getConnectedGameInfo() (vtable slot 3) returns a
    // pointer 0x18 bytes before the structure the fields below expect (hostIpAddress / unresolvedUrl / serverRegion /
    // creatorId / creatorName were found there as empty strings, with the same distances as on 1.26.65). The RakNet connector
    // that dedicated servers use cannot be tested without joining one, so it is treated as "no connection info".
    if (connector != static_cast<RemoteConnector*>(composite->netherNetConnector)) return nullptr;
    auto* shifted = reinterpret_cast<uint8_t*>(info) + 0x18;
    if (!plausibleString(shifted + 0x8) || !plausibleString(shifted + 0x28) || !plausibleString(shifted + 0x48) ||
        !plausibleString(shifted + 0xD0 + 0x60)) {
        return nullptr;
    }
    return reinterpret_cast<SDK::Social::GameConnectionInfo*>(shifted);
}
