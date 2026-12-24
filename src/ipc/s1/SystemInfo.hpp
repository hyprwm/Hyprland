#pragma once

#include <string>

#include "S1.hpp"

namespace IPC::Socket1::SystemInfo {
    std::string getSystemInfo();
    std::string getVersion(IPC::Socket1::eOutputFormat fmt);
    std::string getStatus(IPC::Socket1::eOutputFormat fmt);
};
