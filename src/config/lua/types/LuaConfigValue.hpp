#pragma once

#include <cstdint>
#include <typeinfo>

#include "../../../helpers/memory/Memory.hpp"
#include "../../shared/Types.hpp"
#include "../../supplementary/propRefresher/PropRefresher.hpp"
#include "../../values/types/IParsedValue.hpp"
#include "../../values/types/IValueDefinition.hpp"

extern "C" {
#include <lua.h>
}

namespace Config::Lua {
    enum eParseError : uint8_t {
        PARSE_ERROR_OK = 0,
        PARSE_ERROR_OUT_OF_RANGE,
        PARSE_ERROR_BAD_VALUE,
        PARSE_ERROR_BAD_TYPE,
    };

    struct SParseError {
        eParseError errorCode = PARSE_ERROR_OK;
        std::string message;
    };

    class ILuaConfigValue : public Config::Values::IParsedValue {
      protected:
        ILuaConfigValue() = default;
        bool m_bSetByUser = false;

      private:
        SP<Config::Values::IValueDefinition> m_definition;

      public:
        virtual ~ILuaConfigValue() = default;

        virtual SParseError            parse(lua_State* s) = 0;
        virtual const std::type_info*  underlying()        = 0;
        virtual void const*            data()              = 0;
        virtual std::string            toString()          = 0;
        virtual void                   push(lua_State* s)  = 0;

        virtual void                   reset() = 0;
        virtual Config::INTEGER        asInt();
        virtual Config::FLOAT          asFloat();
        virtual Config::VEC2           asVec2();
        virtual Config::STRING         asString();
        virtual void                   resetSetByUser();
        virtual bool                   setByUser();
        Supplementary::PropRefreshBits refreshBits() const;

        std::optional<const char*>     deprecationNotice() const;

        /* the definition this value was created from, or null for ad-hoc values */
        void        setDefinition(SP<Config::Values::IValueDefinition> definition);

        const bool* setByUserPtr() const;
    };
};
