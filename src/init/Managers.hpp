#pragma once

#include <cstdint>

enum eManagersInitStage : uint8_t;

namespace Core::Managers {
    void create(eManagersInitStage stage);

    // creates only the config manager and what it depends on
    void createForConfigVerification();

    // destroys all managers in the reverse order of creation
    void destroyAll();
}
