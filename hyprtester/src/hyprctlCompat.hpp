#pragma once

#include <vector>
#include <string>
#include <cstdint>

struct SInstanceData {
    std::string id;
    uint64_t    time;
    uint64_t    pid;
    std::string wlSocket;
    bool        valid = true;
};

std::vector<SInstanceData> instances();
int                        connectSocket();
bool                       sendSocketCommand(const std::string& cmd, const int socket);
std::string                getSocketResponse(const int socket);
std::string                getFromSocket(const std::string& cmd);
