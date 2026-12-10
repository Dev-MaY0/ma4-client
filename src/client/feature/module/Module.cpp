#include "pch.h"
#include "Module.h"
#include "mc/Layout.h"
#include "util/Logger.h"
#include "util/Util.h"
#include "client/misc/ClientMessageQueue.h"
#include <format>

#include "client/event/events/RenderLayerEvent.h"
#include "client/event/events/RenderOverlayEvent.h"

bool Module::shouldListenToEvent(uint32_t eventHash) {
    const bool isRenderEvent = eventHash == RenderLayerEvent::hash || eventHash == RenderOverlayEvent::hash;
    return !isRenderEvent || shouldRenderWithTabList() || !Ma4::getModuleManager().shouldHideModulesForTabList();
}

bool Module::layoutSupported() const {
    return SDK::layout::moduleVerified(modName);
}

void Module::onListenerFault(unsigned long exceptionCode, const void* address) {
    // Where did it happen: image + offset (ma4.dll+0x... / Minecraft.Windows.exe+0x...), so a crash report can be matched
    std::string where = "unknown";
    if (address) {
        HMODULE mod = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCWSTR>(address), &mod) &&
            mod) {
            wchar_t path[MAX_PATH] {};
            GetModuleFileNameW(mod, path, MAX_PATH);
            std::wstring full = path;
            const auto slash = full.find_last_of(L"\\/");
            where = util::WStrToStr(slash == std::wstring::npos ? full : full.substr(slash + 1));
            where += std::format("+0x{:X}", reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(mod));
        } else {
            where = std::format("{:p}", address);
        }
    }
    Logger::Warn("MODULE FAULT {}: exception 0x{:X} at {}; the module was switched off", modName, exceptionCode, where);
    if (!faulted.exchange(true)) {
        Ma4::getClientMessageQueue().push(
            util::Format("&c[ma4] " + modName + " was turned off because it crashed. Turn it on again to retry."));
    }
}

void Module::loadConfig(SettingGroup& resolvedGroup) {
    resolvedGroup.forEach([&](std::shared_ptr<Setting> set) {
        this->settings->forEach([&](std::shared_ptr<Setting> modSet) {
            if (modSet->name() == set->name()) {
                std::visit(
                    [&](auto&& obj) {
                        *modSet->value = obj;
                        modSet->update();
                    },
                    set->resolvedValue);
            }
        });
    });
    afterLoadConfig();
}

std::shared_ptr<Setting> Module::addSetting(std::string const& internalName, std::wstring const& disp,
                                            std::wstring const& desc, ValueType& val, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, disp, desc, condition);
    set->value = &val;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSetting(std::string const& internalName, LocalizedString const& disp,
                                            std::wstring const& desc, ValueType& val, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, disp, desc, condition);
    set->value = &val;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSetting(std::string const& internalName, std::wstring const& disp,
                                            LocalizedString const& desc, ValueType& val, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, disp, desc, condition);
    set->value = &val;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSetting(std::string const& internalName, LocalizedString const& disp,
                                            LocalizedString const& desc, ValueType& val, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, disp, desc, condition);
    set->value = &val;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addEnumSetting(std::string const& internalName, std::wstring const& displayName,
                                                std::wstring const& desc, EnumData& dat, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->enumData = &dat;
    set->value = dat.getValue();
    set->defaultValue = EnumValue(0); // harcoded
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addEnumSetting(std::string const& internalName, LocalizedString const& displayName,
                                                std::wstring const& desc, EnumData& dat, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->enumData = &dat;
    set->value = dat.getValue();
    set->defaultValue = EnumValue(0); // harcoded
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addEnumSetting(std::string const& internalName, std::wstring const& displayName,
                                                LocalizedString const& desc, EnumData& dat,
                                                Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->enumData = &dat;
    set->value = dat.getValue();
    set->defaultValue = EnumValue(0); // harcoded
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addEnumSetting(std::string const& internalName, LocalizedString const& displayName,
                                                LocalizedString const& desc, EnumData& dat,
                                                Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->enumData = &dat;
    set->value = dat.getValue();
    set->defaultValue = EnumValue(0); // harcoded
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSliderSetting(std::string const& internalName, std::wstring const& displayName,
                                                  std::wstring const& desc, ValueType& val, ValueType min,
                                                  ValueType max, ValueType interval, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->value = &val;
    set->min = min;
    set->max = max;
    set->interval = interval;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSliderSetting(std::string const& internalName, LocalizedString const& displayName,
                                                  std::wstring const& desc, ValueType& val, ValueType min,
                                                  ValueType max, ValueType interval, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->value = &val;
    set->min = min;
    set->max = max;
    set->interval = interval;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSliderSetting(std::string const& internalName, std::wstring const& displayName,
                                                  LocalizedString const& desc, ValueType& val, ValueType min,
                                                  ValueType max, ValueType interval, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->value = &val;
    set->min = min;
    set->max = max;
    set->interval = interval;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addSliderSetting(std::string const& internalName, LocalizedString const& displayName,
                                                  LocalizedString const& desc, ValueType& val, ValueType min,
                                                  ValueType max, ValueType interval, Setting::Condition condition) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc, condition);
    set->value = &val;
    set->min = min;
    set->max = max;
    set->interval = interval;
    set->defaultValue = val;
    settings->addSetting(set);
    return set;
}

std::shared_ptr<Setting> Module::addActionSetting(std::string const& internalName, LocalizedString const& displayName,
                                                  LocalizedString const& desc, std::function<void()> action) {
    auto set = std::make_shared<Setting>(internalName, displayName, desc);
    set->ownedValue = std::make_unique<ValueType>(ActionValue {});
    set->value = set->ownedValue.get();
    set->defaultValue = ActionValue {};
    set->action = std::move(action);
    settings->addSetting(set);
    return set;
}
