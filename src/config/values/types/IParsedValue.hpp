#pragma once

#include <optional>
#include <string>
#include <typeinfo>

namespace Config::Values {
    /*
        A parsed value, independent of where it came from (config, window rule, layer rule).

        Config values own one of these. Rule effects use them as opaque overrides:
        the plugin registers an IValueDefinition as the schema, and the parsed override is
        stored per-window / per-layer.
    */
    class IParsedValue {
      public:
        virtual ~IParsedValue() = default;

        /*
            Pointer to the concrete stored value, e.g. Config::CCssGapData*.
            Must match underlying().
        */
        virtual const void* data() = 0;

        /*
            Pointer used by config value bindings. Complex types return their
            IComplexConfigValue base here so CConfigValue<IComplexConfigValue> keeps working.
        */
        virtual const void* configData() {
            return data();
        }

        /* typeid of the concrete stored value pointed to by data() */
        virtual const std::type_info* underlying() = 0;

        virtual std::string           toString() = 0;

        /* typed access to data(). Returns nullopt if the stored type doesn't match. */
        template <typename T>
        std::optional<T> get() {
            if (!underlying() || *underlying() != typeid(T) || !data())
                return std::nullopt;

            return *static_cast<const T*>(data());
        }
    };
}
