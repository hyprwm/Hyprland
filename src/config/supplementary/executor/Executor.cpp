#include "Executor.hpp"

#include "../../../event/EventBus.hpp"
#include "../../../Compositor.hpp"
#include "../../../input/InputManager.hpp"
#include "../../../desktop/rule/windowRule/WindowRule.hpp"
#include "../../../desktop/rule/Engine.hpp"
#include "../../../desktop/state/FocusState.hpp"
#include "../../../token/TokenManager.hpp"
#include "../../../output/Monitor.hpp"
#include "../../../desktop/view/window/Window.hpp"

#include <hyprutils/string/String.hpp>
#include <chrono>

using namespace Config::Supplementary;
using namespace Hyprutils::String;

UP<CExecutor>& Config::Supplementary::executor() {
    static UP<CExecutor> p;
    return p;
}

CExecutor::CExecutor() {
    m_listeners.init = Event::bus()->m_events.start.listen([this] {
        if (m_firstExecDispatched)
            return;

        m_isStartup = true;

        // update dbus env
        if (Core::compositor()->shouldManageSdEnv())
            spawnRaw(
#ifdef USES_SYSTEMD
                "systemctl --user import-environment DISPLAY WAYLAND_DISPLAY HYPRLAND_INSTANCE_SIGNATURE XDG_CURRENT_DESKTOP "
                "XDG_SESSION_TYPE QT_QPA_PLATFORMTHEME PATH XDG_DATA_DIRS && hash "
                "dbus-update-activation-environment 2>/dev/null && "
#endif
                "dbus-update-activation-environment --systemd WAYLAND_DISPLAY XDG_CURRENT_DESKTOP "
                "XDG_SESSION_TYPE HYPRLAND_INSTANCE_SIGNATURE QT_QPA_PLATFORMTHEME PATH XDG_DATA_DIRS");

        m_firstExecDispatched = true;

        for (auto const& c : m_execOnce)
            spawn(c);

        m_execOnce.clear(); // free some kb of memory :P

        m_isStartup = false;

        // set input, fixes some certain issues
        Input::mgr()->setKeyboardLayout();
        Input::mgr()->setPointerConfigs();
        Input::mgr()->setTouchDeviceConfigs();
        Input::mgr()->setTabletConfigs();

        // check for user's possible errors with their setup and notify them if needed
        // this is additionally guarded because exiting safe mode will re-run this.
        Core::compositor()->performUserChecks();

        m_listeners.shutdown = Event::bus()->m_events.exit.listen([this] {
            for (auto const& c : m_execShutdown)
                spawn(c);
            m_execShutdown.clear();
        });
    });
}

void CExecutor::applyRuleToProc(SP<Desktop::Rule::CWindowRule> rule, int64_t pid, const std::string& token) {
    rule->markAsExecRule(token, pid, false /* TODO: could be nice. */);
    rule->registerMatch(Desktop::Rule::RULE_PROP_EXEC_TOKEN, token);
    rule->registerMatch(Desktop::Rule::RULE_PROP_EXEC_PID, std::to_string(pid));
    Desktop::Rule::ruleEngine()->registerRule(std::move(rule));
    LOG(Log::DEBUG, "Applied rule arguments for exec, pid {}.", pid);
}

void CExecutor::addExecOnce(SExecRequest&& cmd) {
    m_execOnce.emplace_back(std::move(cmd));
}

void CExecutor::addExecShutdown(SExecRequest&& cmd) {
    m_execShutdown.emplace_back(std::move(cmd));
}

void CExecutor::setStartup(bool starting) {
    m_isStartup = starting;
}

std::optional<uint64_t> CExecutor::spawn(const std::string& args) {
    return spawnWithRules(args);
}

std::optional<uint64_t> CExecutor::spawn(const SExecRequest& args) {
    if (args.rule)
        return spawnWithRules(args.exec, nullptr, args.rule);

    return args.withRules ? spawn(args.exec) : spawnRaw(args.exec);
}

std::optional<uint64_t> CExecutor::spawnRaw(const std::string& args) {
    return spawnRawProc(args);
}

std::optional<uint64_t> CExecutor::spawnWithRules(std::string args, PHLWORKSPACE pInitialWorkspace) {
    return spawnWithRules(std::move(args), pInitialWorkspace, nullptr);
}

std::optional<uint64_t> CExecutor::spawnWithRules(std::string args, PHLWORKSPACE pInitialWorkspace, SP<Desktop::Rule::CWindowRule> rule) {
    args = trim(args);

    std::string RULES = "";

    if (args[0] == '[') {
        // we have exec rules
        const auto end = args.find_first_of(']');
        if (end == std::string::npos)
            return std::nullopt;

        RULES = args.substr(1, end - 1);
        args  = args.substr(end + 1);
    }

    SP<Desktop::Rule::CWindowRule> legacyRule;

    if (!RULES.empty()) {
        auto builtRule = Desktop::Rule::CWindowRule::buildFromExecString(std::move(RULES));
        if (!builtRule) {
            LOG(Log::ERR, "Failed to parse exec rule: {}", builtRule.error());
            return std::nullopt;
        }

        legacyRule = std::move(*builtRule);
    }

    if (!legacyRule && !rule)
        return spawnRawProc(args, pInitialWorkspace);

    const auto TOKEN = Token::mgr()->registerNewToken(nullptr, std::chrono::seconds(1));
    const auto PROC  = spawnRawProc(args, pInitialWorkspace, TOKEN);

    if (!PROC || !*PROC)
        return std::nullopt;

    if (legacyRule)
        applyRuleToProc(std::move(legacyRule), *PROC, TOKEN);
    if (rule)
        applyRuleToProc(std::move(rule), *PROC, TOKEN);

    return PROC;
}

std::vector<std::pair<std::string, std::string>> CExecutor::getHyprlandLaunchEnv(PHLWORKSPACE pInitialWorkspace) {
    static auto PINITIALWSTRACKING        = CConfigValue<Config::INTEGER>("misc:initial_workspace_tracking");
    static auto PINITIALWSTRACKINGTIMEOUT = CConfigValue<Config::INTEGER>("misc:initial_workspace_token_timeout");

    if (!*PINITIALWSTRACKING || m_isStartup)
        return {};

    const auto PMONITOR = Desktop::focusState()->monitor();
    if (!PMONITOR || !PMONITOR->m_activeWorkspace)
        return {};

    std::vector<std::pair<std::string, std::string>> result;

    if (!pInitialWorkspace) {
        if (PMONITOR->m_activeSpecialWorkspace)
            pInitialWorkspace = PMONITOR->m_activeSpecialWorkspace;
        else
            pInitialWorkspace = PMONITOR->m_activeWorkspace;
    }

    const auto TIMEOUT = (*PINITIALWSTRACKING == 2) ? std::chrono::seconds(std::chrono::months(1337)) : std::chrono::seconds(*PINITIALWSTRACKINGTIMEOUT);
    result.emplace_back("HL_INITIAL_WORKSPACE_TOKEN",
                        Token::mgr()->registerNewToken(
                            Desktop::View::SInitialWorkspaceToken{{}, pInitialWorkspace->id(), pInitialWorkspace->addressableName(), pInitialWorkspace->type()}, TIMEOUT));

    return result;
}

std::optional<uint64_t> CExecutor::spawnRawProc(const std::string& args, PHLWORKSPACE pInitialWorkspace, const std::string& execRuleToken) {
    LOG(Log::DEBUG, "[executor] Executing {}", args);

    const auto HLENV = getHyprlandLaunchEnv(pInitialWorkspace);

    pid_t      child = fork();
    if (child < 0) {
        LOG(Log::DEBUG, "Fail to fork");
        return std::nullopt;
    }
    if (child == 0) {
        // run in child
        Core::compositor()->restoreNofile();

        sigset_t set;
        sigemptyset(&set);
        sigprocmask(SIG_SETMASK, &set, nullptr);

        for (auto const& e : HLENV) {
            setenv(e.first.c_str(), e.second.c_str(), 1);
        }
        setenv("WAYLAND_DISPLAY", Core::compositor()->m_wlDisplaySocket.c_str(), 1);
        if (!execRuleToken.empty())
            setenv(Desktop::Rule::EXEC_RULE_ENV_NAME, execRuleToken.c_str(), true);

        int devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull != -1) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }

        execl("/bin/sh", "/bin/sh", "-c", args.c_str(), nullptr);

        // exit child
        _exit(0);
    }
    // run in parent

    LOG(Log::DEBUG, "[executor] Process created with pid {}", child);

    return child;
}

bool CExecutor::spawnRawSync(const std::string& args, std::chrono::milliseconds timeout) {
    const auto PROC = spawnRawProc(args);
    if (!PROC)
        return false;

    const auto CHILD    = sc<pid_t>(*PROC);
    const auto DEADLINE = std::chrono::steady_clock::now() + timeout;

    while (std::chrono::steady_clock::now() < DEADLINE) {
        const pid_t RET = waitpid(CHILD, nullptr, WNOHANG);
        if (RET == CHILD || (RET < 0 && errno == ECHILD))
            return true;
        if (RET < 0 && errno != EINTR)
            break;

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    kill(CHILD, SIGKILL);
    while (waitpid(CHILD, nullptr, 0) < 0 && errno == EINTR) {
        ;
    }

    return false;
}
