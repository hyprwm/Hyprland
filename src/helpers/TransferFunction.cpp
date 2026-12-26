#include "TransferFunction.hpp"
#include "../config/ConfigValue.hpp"
#include "../event/EventBus.hpp"
#include <string>
#include <unordered_map>

using namespace NTransferFunction;

static std::unordered_map<std::string, eTF> const table = {{"auto", TF_AUTO}, {"srgb", TF_SRGB}, {"gamma22", TF_GAMMA22}};

eTF                                               NTransferFunction::fromString(const std::string tfName) {
    auto it = table.find(tfName);
    if (it == table.end())
        return TF_GAMMA22;
    return it->second;
}

// auto is only for monitor rules, to follow this option
static eTF fromGlobalString(const std::string& tfName) {
    return fromString(tfName) == TF_SRGB ? TF_SRGB : TF_GAMMA22;
}

eTF NTransferFunction::fromConfig() {
    static auto PSDREOTF = CConfigValue<Config::STRING>("render:cm_sdr_eotf");
    static auto sdrEOTF  = fromGlobalString(*PSDREOTF);
    static auto P        = Event::bus()->m_events.config.reloaded.listen([]() { sdrEOTF = fromGlobalString(*PSDREOTF); });

    return sdrEOTF;
}
