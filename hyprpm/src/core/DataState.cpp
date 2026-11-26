#include "DataState.hpp"
#include <sys/stat.h>
#include <toml++/toml.hpp>
#include <cerrno>
#include <system_error>
#include <print>
#include <sstream>
#include <unistd.h>
#include <fstream>
#include "PluginManager.hpp"
#include "../helpers/Die.hpp"
#include "../helpers/Sys.hpp"
#include "../helpers/StringUtils.hpp"

static std::string getTempRoot() {
    static auto ENV = getenv("XDG_RUNTIME_DIR");
    if (!ENV) {
        std::println("\nERROR: XDG_RUNTIME_DIR not set!");
        exit(1);
    }

    const auto STR = ENV + std::string{"/hyprpm/"};

    if (!std::filesystem::exists(STR))
        mkdir(STR.c_str(), S_IRWXU);

    return STR;
}

static bool stateError(const std::string& message) {
    std::println("\n[ERR] {}", message);
    return false;
}

bool DataState::isSafeRepoName(const std::string& name) {
    if (name.empty() || name == "." || name == "..")
        return false;

    const std::filesystem::path asPath{name};
    if (asPath.has_root_path() || asPath.has_parent_path() || asPath.filename() != name)
        return false;

    for (const char c : name) {
        if (c == '/' || c == '\\' || c == '\0' || c == '`' || c == '$' || c == '(' || c == ')' || c == '\'' || c == '"')
            return false;
    }

    return true;
}

bool DataState::containedInDirectory(const std::filesystem::path& root, const std::filesystem::path& candidate) {
    std::error_code rootEc, candEc;
    const auto      rootCanon = std::filesystem::weakly_canonical(root, rootEc);
    const auto      candCanon = std::filesystem::weakly_canonical(candidate, candEc);
    if (rootEc || candEc || rootCanon.empty() || candCanon.empty())
        return false;

    const auto rel = candCanon.lexically_relative(rootCanon);
    if (rel.empty() || rel == ".")
        return false;

    for (const auto& part : rel) {
        if (part == "..")
            return false;
    }

    return true;
}

static bool writeAllAndClose(int fd, const std::string& str) {
    size_t written = 0;
    while (written < str.size()) {
        const ssize_t n = ::write(fd, str.data() + written, str.size() - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            ::close(fd);
            return false;
        }
        written += static_cast<size_t>(n);
    }

    return ::close(fd) == 0;
}

static void removeOwnedFile(const std::filesystem::path& path) {
    std::error_code ec;
    const auto      status = std::filesystem::symlink_status(path, ec);
    if (ec || status.type() != std::filesystem::file_type::regular)
        return;

    std::filesystem::remove(path, ec);
}

static void removePendingFile(const std::string& path) {
    std::error_code ec;
    const auto      status = std::filesystem::symlink_status(path, ec);
    if (ec || status.type() != std::filesystem::file_type::regular)
        return;

    const bool removed = NSys::root::removeRecursive(path);
    (void)removed;
}

// write the state to a file
static bool writeState(const std::string& str, const std::string& to) {
    std::string staging = std::format("{}.temp-state-XXXXXX", getTempRoot());
    const int   fd      = mkstemp(staging.data());
    if (fd < 0)
        return false;

    if (!writeAllAndClose(fd, str)) {
        removeOwnedFile(staging);
        return false;
    }

    const auto suffix = staging.rfind('-');
    if (suffix == std::string::npos) {
        removeOwnedFile(staging);
        return false;
    }

    // install truncates its destination. Publish a unique sibling, then rename it into place.
    const auto      pending = to + ".hyprpm-" + staging.substr(suffix + 1);
    std::error_code ec;
    const auto      pendingStatus = std::filesystem::symlink_status(pending, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        removeOwnedFile(staging);
        return false;
    }
    if (!ec && pendingStatus.type() != std::filesystem::file_type::not_found) {
        removeOwnedFile(staging);
        return false;
    }

    if (!NSys::root::install(staging, pending, "644")) {
        removeOwnedFile(staging);
        removePendingFile(pending);
        return false;
    }

    removeOwnedFile(staging);

    if (NSys::root::moveFile(pending, to))
        return true;

    removePendingFile(pending);
    return false;
}

#ifdef HYPRPM_TESTING
bool writeStateForTest(const std::string& str, const std::string& to) {
    return writeState(str, to);
}
#endif

std::filesystem::path DataState::getDataStatePath() {
    return std::filesystem::path(std::format("/var/cache/hyprpm/{}", g_pPluginManager->m_szUsername));
}

std::string DataState::getHeadersPath() {
    return getDataStatePath() / "headersRoot";
}

std::vector<std::filesystem::path> DataState::getPluginStates() {
    ensureStateStoreExists();

    std::vector<std::filesystem::path> states;
    for (const auto& entry : std::filesystem::directory_iterator(getDataStatePath())) {
        if (!entry.is_directory() || entry.path().stem() == "headersRoot")
            continue;

        const auto stateFile = entry.path() / "state.toml";
        if (!std::filesystem::exists(stateFile))
            continue;

        states.emplace_back(stateFile);
    }
    return states;
}

void DataState::ensureStateStoreExists() {
    std::error_code ec;
    if (!std::filesystem::exists(getHeadersPath(), ec) || ec) {
        std::println("{}", infoString("The hyprpm state store doesn't exist. Creating now..."));
        if (!std::filesystem::exists("/var/cache/hyprpm/", ec) || ec) {
            if (!NSys::root::createDirectory("/var/cache/hyprpm", "755"))
                Debug::die("ensureStateStoreExists: Failed to run a superuser cmd");
        }
        if (!std::filesystem::exists(getDataStatePath(), ec) || ec) {
            if (!NSys::root::createDirectory(getDataStatePath().string(), "755"))
                Debug::die("ensureStateStoreExists: Failed to run a superuser cmd");
        }
        if (!NSys::root::createDirectory(getHeadersPath(), "755"))
            Debug::die("ensureStateStoreExists: Failed to run a superuser cmd");
    }
}

bool DataState::addNewPluginRepo(const SPluginRepository& repo) {
    ensureStateStoreExists();

    if (!isSafeRepoName(repo.name) || !containedInDirectory(getDataStatePath(), getDataStatePath() / repo.name))
        return stateError("addNewPluginRepo: invalid repository name");

    const auto      PATH = getDataStatePath() / repo.name;

    std::error_code ec;
    if (!std::filesystem::exists(PATH, ec) || ec) {
        if (!NSys::root::createDirectory(PATH.string(), "755"))
            return stateError("addNewPluginRepo: failed to create cache dir");
    }
    // clang-format off
    auto DATA = toml::table{
        {"repository", toml::table{
            {"name", repo.name},
            {"author", repo.author},
            {"hash", repo.hash},
            {"url", repo.url},
            {"rev", repo.rev}
        }}
    };
    for (auto const& p : repo.plugins) {
        const auto filename = std::format("{}.so", p.name);

        // copy .so to the good place and chmod 755
        if (std::filesystem::exists(p.filename)) {
            if (!NSys::root::install(p.filename, (PATH / filename).string(), "0755"))
                return stateError("addNewPluginRepo: failed to install so file");
        }

        DATA.emplace(p.name, toml::table{
            {"filename", filename},
            {"enabled", p.enabled},
            {"failed", p.failed}
        });
    }
    // clang-format on

    std::stringstream ss;
    ss << DATA;

    if (!writeState(ss.str(), (PATH / "state.toml").string()))
        return stateError(failureString("Failed to write plugin state"));

    return true;
}

bool DataState::pluginRepoExists(const SPluginRepoIdentifier& identifier) {
    ensureStateStoreExists();

    for (const auto& stateFile : getPluginStates()) {
        const auto STATE  = toml::parse_file(stateFile.c_str());
        const auto NAME   = STATE["repository"]["name"].value_or("");
        const auto AUTHOR = STATE["repository"]["author"].value_or("");
        const auto URL    = STATE["repository"]["url"].value_or("");

        if (identifier.matches(URL, NAME, AUTHOR))
            return true;
    }

    return false;
}

bool DataState::removePluginRepo(const SPluginRepoIdentifier& identifier) {
    ensureStateStoreExists();

    for (const auto& stateFile : getPluginStates()) {
        const auto STATE  = toml::parse_file(stateFile.c_str());
        const auto NAME   = STATE["repository"]["name"].value_or("");
        const auto AUTHOR = STATE["repository"]["author"].value_or("");
        const auto URL    = STATE["repository"]["url"].value_or("");

        if (identifier.matches(URL, NAME, AUTHOR)) {
            // unload the plugins!!
            for (const auto& file : std::filesystem::directory_iterator(stateFile.parent_path())) {
                if (!file.path().string().ends_with(".so"))
                    continue;

                g_pPluginManager->loadUnloadPlugin(std::filesystem::absolute(file.path()), false);
            }

            const auto PATH = stateFile.parent_path().string();

            if (PATH.contains('\'') || !containedInDirectory("/var/cache/hyprpm", stateFile.parent_path()))
                return stateError("removePluginRepo: refused to remove repository");

            // scary!
            if (!NSys::root::removeRecursive(PATH))
                return stateError("removePluginRepo: failed to remove dir");
            return true;
        }
    }

    return true;
}

bool DataState::updateGlobalState(const SGlobalState& state) {
    ensureStateStoreExists();

    const auto      PATH = getDataStatePath();

    std::error_code ec;
    if (!std::filesystem::exists(PATH, ec) || ec) {
        if (!NSys::root::createDirectory(PATH.string(), "755"))
            return stateError("updateGlobalState: failed to create dir");
    }
    // clang-format off
    auto DATA = toml::table{
        {"state", toml::table{
            {"hash", state.headersAbiCompiled},
            {"dont_warn_install", state.dontWarnInstall},
            {"system_headers", state.useSystemHeaders},
        }}
    };
    // clang-format on

    std::stringstream ss;
    ss << DATA;

    if (!writeState(ss.str(), (PATH / "state.toml").string()))
        return stateError(failureString("Failed to write plugin state"));

    return true;
}

SGlobalState DataState::readGlobalState() {
    const auto      stateFile = getDataStatePath() / "state.toml";

    std::error_code ec;
    if (!std::filesystem::exists(stateFile, ec) || ec)
        return SGlobalState{};

    auto         DATA = toml::parse_file(stateFile.c_str());

    SGlobalState state;
    state.headersAbiCompiled = DATA["state"]["hash"].value_or("");
    state.dontWarnInstall    = DATA["state"]["dont_warn_install"].value_or(false);
    state.useSystemHeaders   = DATA["state"]["system_headers"].value_or(false);

    return state;
}

SGlobalState DataState::getGlobalState() {
    ensureStateStoreExists();
    return readGlobalState();
}

std::vector<SPluginRepository> DataState::getAllRepositories() {
    ensureStateStoreExists();

    std::vector<SPluginRepository> repos;
    for (const auto& stateFile : getPluginStates()) {
        const auto        STATE = toml::parse_file(stateFile.c_str());

        const auto        NAME   = STATE["repository"]["name"].value_or("");
        const auto        AUTHOR = STATE["repository"]["author"].value_or("");
        const auto        URL    = STATE["repository"]["url"].value_or("");
        const auto        REV    = STATE["repository"]["rev"].value_or("");
        const auto        HASH   = STATE["repository"]["hash"].value_or("");

        SPluginRepository repo;
        repo.hash   = HASH;
        repo.name   = NAME;
        repo.author = AUTHOR;
        repo.url    = URL;
        repo.rev    = REV;

        for (const auto& [key, val] : STATE) {
            if (key == "repository")
                continue;

            const auto ENABLED  = STATE[key]["enabled"].value_or(false);
            const auto FAILED   = STATE[key]["failed"].value_or(false);
            const auto FILENAME = STATE[key]["filename"].value_or("");

            repo.plugins.push_back(SPlugin{std::string{key.str()}, FILENAME, ENABLED, FAILED});
        }

        repos.push_back(repo);
    }

    return repos;
}

bool DataState::setPluginEnabled(const SPluginRepoIdentifier& identifier, bool enabled) {
    ensureStateStoreExists();

    for (const auto& stateFile : getPluginStates()) {
        const auto STATE = toml::parse_file(stateFile.c_str());
        for (const auto& [key, val] : STATE) {
            if (key == "repository")
                continue;

            switch (identifier.type) {
                case IDENTIFIER_NAME:
                    if (key.str() != identifier.name)
                        continue;
                    break;
                case IDENTIFIER_AUTHOR_NAME:
                    if (STATE["repository"]["author"] != identifier.author || key.str() != identifier.name)
                        continue;
                    break;
                default: return false;
            }

            const auto FAILED = STATE[key]["failed"].value_or(false);

            // a plugin that failed to build cannot be enabled, but can always be disabled
            if (FAILED && enabled)
                return false;

            auto modifiedState = STATE;
            (*modifiedState[key].as_table()).insert_or_assign("enabled", enabled);

            std::stringstream ss;
            ss << modifiedState;

            if (!writeState(ss.str(), stateFile.string()))
                Debug::die("{}", failureString("Failed to write plugin state"));

            return true;
        }
    }

    return false;
}

void DataState::purgeAllCache() {
    std::error_code ec;
    if (!std::filesystem::exists(getDataStatePath()) && !ec) {
        std::println("{}", infoString("Nothing to do"));
        return;
    }

    const auto PATH = getDataStatePath().string();
    if (PATH.contains('\''))
        return;
    // scary!
    if (!NSys::root::removeRecursive(PATH))
        Debug::die("Failed to run a superuser cmd");
}
