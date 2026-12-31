#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include "Plugin.hpp"

struct SGlobalState {
    std::string headersAbiCompiled = "";
    bool        dontWarnInstall    = false;
    bool        useSystemHeaders   = false;
};

namespace DataState {
    std::filesystem::path              getDataStatePath();
    std::string                        getHeadersPath();
    std::vector<std::filesystem::path> getPluginStates();
    void                               ensureStateStoreExists();
    bool                               isSafeRepoName(const std::string& name);
    bool                               containedInDirectory(const std::filesystem::path& root, const std::filesystem::path& candidate);
    bool                               addNewPluginRepo(const SPluginRepository& repo);
    bool                               removePluginRepo(const SPluginRepoIdentifier& identifier);
    bool                               pluginRepoExists(const SPluginRepoIdentifier& identifier);
    bool                               updateGlobalState(const SGlobalState& state);
    void                               purgeAllCache();
    SGlobalState                       readGlobalState();
    SGlobalState                       getGlobalState();
    bool                               setPluginEnabled(const SPluginRepoIdentifier& identifier, bool enabled);
    std::vector<SPluginRepository>     getAllRepositories();
};
