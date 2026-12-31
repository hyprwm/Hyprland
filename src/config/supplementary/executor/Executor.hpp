#pragma once

#include <string>
#include <vector>
#include <optional>
#include <utility>
#include <cstdint>
#include "../../../helpers/signal/Signal.hpp"
#include "../../../helpers/memory/Memory.hpp"
#include "../../../desktop/DesktopTypes.hpp"
#include "../../../desktop/rule/windowRule/WindowRule.hpp"
#include "../../../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

namespace Config::Supplementary {
    struct SExecRequest {
        std::string exec      = "";
        bool        withRules = false;

        // if this rule is passed, don't put any match: on it, executor will do it
        // for you
        // also dont set withRules
        SP<Desktop::Rule::CWindowRule> rule;
    };

    class CExecutor : public Core::Manager<Event::CEventBus> {
      public:
        CExecutor();
        ~CExecutor() = default;

        void                    addExecOnce(SExecRequest&& cmd);
        void                    addExecShutdown(SExecRequest&& cmd);
        void                    setStartup(bool starting);

        std::optional<uint64_t> spawn(const std::string& args);
        std::optional<uint64_t> spawn(const SExecRequest& args);
        std::optional<uint64_t> spawnRaw(const std::string& args);

        std::optional<uint64_t> spawnRawProc(const std::string&, PHLWORKSPACE pInitialWorkspace = nullptr, const std::string& execRuleToken = "");
        bool                    spawnRawSync(const std::string& args, std::chrono::milliseconds timeout);
        std::optional<uint64_t> spawnWithRules(std::string, PHLWORKSPACE pInitialWorkspace = nullptr);

      private:
        std::vector<SExecRequest>                        m_execOnce, m_execShutdown;

        void                                             applyRuleToProc(SP<Desktop::Rule::CWindowRule> rule, int64_t pid, const std::string& token);
        std::optional<uint64_t>                          spawnWithRules(std::string, PHLWORKSPACE, SP<Desktop::Rule::CWindowRule> rule);
        std::vector<std::pair<std::string, std::string>> getHyprlandLaunchEnv(PHLWORKSPACE pInitialWorkspace);

        struct {
            CHyprSignalListener init;
            CHyprSignalListener shutdown;
        } m_listeners;

        bool m_firstExecDispatched = false;
        bool m_isStartup           = false;
    };

    UP<CExecutor>& executor();
};
