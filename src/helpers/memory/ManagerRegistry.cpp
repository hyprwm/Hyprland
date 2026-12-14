#include "ManagerRegistry.hpp"
#include "../../debug/log/Logger.hpp"

#include <cstdlib>
#include <cxxabi.h>
#include <memory>
#include <string>

static std::string demangle(const std::type_info& type) {
    int                                         status = 0;
    std::unique_ptr<char, decltype(&std::free)> name{abi::__cxa_demangle(type.name(), nullptr, nullptr, &status), &std::free};

    return status == 0 && name ? std::string{name.get()} : std::string{type.name()};
}

void Core::logManagerCreate(const std::type_info& type) {
    LOG(Log::DEBUG, "Creating {}", demangle(type));
}

void Core::logManagerDestroy(const std::type_info& type) {
    LOG(Log::DEBUG, "Destroying {}", demangle(type));
}
