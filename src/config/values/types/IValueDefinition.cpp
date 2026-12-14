#include "IValueDefinition.hpp"

using namespace Config::Values;
using namespace Config;

IValueDefinition::IValueDefinition(Supplementary::PropRefreshBits refreshProps, const char* deprecationNotice) :
    m_deprecationNotice(deprecationNotice), m_refreshProps(refreshProps) {}

const char* IValueDefinition::name() const {
    return m_name;
}

const char* IValueDefinition::description() const {
    return m_description;
}

Supplementary::PropRefreshBits IValueDefinition::refreshBits() const {
    return m_refreshProps;
}

std::optional<const char*> IValueDefinition::deprecationNotice() const {
    return m_deprecationNotice ? std::optional<const char*>{m_deprecationNotice} : std::nullopt;
}
