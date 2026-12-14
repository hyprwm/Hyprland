#pragma once

#include "Target.hpp"
#include "../../desktop/DesktopTypes.hpp"

#include <optional>
#include <string>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace State::Workspace {
    class CWorkspaceResolver : public Core::Manager<> {
      public:
        STarget getWorkspaceTargetFromString(const std::string&, std::optional<PHLMONITOR> = std::nullopt);
    };

    UP<CWorkspaceResolver>& resolver();
}
