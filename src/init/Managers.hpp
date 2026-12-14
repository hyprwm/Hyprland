#pragma once

#include <cstdint>

namespace Core {

    enum class eManagersInitStage : uint8_t;

    namespace Managers {
        void create(eManagersInitStage stage);

        // creates only the config manager and what it depends on
        void createForConfigVerification();

        // destroys all managers in the reverse order of creation
        void destroyAll();
    }
}
