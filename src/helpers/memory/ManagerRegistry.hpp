#pragma once

#include "Memory.hpp"

#include <array>
#include <tuple>
#include <cstddef>
#include <typeinfo>
#include <type_traits>
#include <utility>

namespace Core {
    template <typename... Ts>
    struct STypeList {};

    // Inherit to declare which managers have to be created before, and destroyed after, this one.
    template <typename... Deps>
    struct Manager {
        using Dependencies = STypeList<Deps...>;
    };

    // Specialize for types that can't inherit Manager<>, e.g. ones from other libraries.
    template <typename T>
    struct SManagerDependencies {
        using Type = T::Dependencies;
    };

    template <typename T>
    struct SDefaultManagerFactory {
        static UP<T> create() {
            return makeUnique<T>();
        }
    };

    template <typename T>
    struct SManagerPointee;

    template <typename T>
    struct SManagerPointee<UP<T>&> {
        using Type = T;
    };

    template <auto Getter>
    using ManagerTypeOf = SManagerPointee<decltype(Getter())>::Type;

    void logManagerCreate(const std::type_info& type);
    void logManagerDestroy(const std::type_info& type);

    // A singleton owned by a registry stage. Getter is its `UP<T>& getter()`,
    // Factory provides `static UP<T> create()` for non-default construction.
    template <auto Getter, typename Factory = SDefaultManagerFactory<ManagerTypeOf<Getter>>>
    struct SManaged {
        using Type = ManagerTypeOf<Getter>;

        static void create() {
            if (Getter())
                return;

            logManagerCreate(typeid(Type));
            Getter() = Factory::create();

            if constexpr (requires(Type& t) { t.postInit(); })
                Getter()->postInit();
        }

        static void destroy() {
            if (!Getter())
                return;

            logManagerDestroy(typeid(Type));
            Getter().reset();
        }

        // constructs the getter's static storage without creating the manager
        static void ensureStorage() {
            std::ignore = Getter();
        }
    };

    struct SEmptyManagerStage {
        template <typename T>
        static consteval bool contains() {
            return false;
        }

        template <typename T>
        static void createWithDeps() {
            ;
        }
    };

    // A set of managers created together. The creation order is computed at compile time from the
    // declared dependencies, with the order of Entries as the tie-breaker. Dependencies may live in
    // this stage or in any earlier one (Prev).
    template <typename Prev, typename... Entries>
    class CManagerStage {
      public:
        template <typename T>
        static consteval bool contains() {
            return indexOf<T>() != NOT_FOUND || Prev::template contains<T>();
        }

        static void createAll() {
            [&]<size_t... I>(std::index_sequence<I...>) { (Entries...[ORDER[I]] ::create(), ...); }(std::index_sequence_for<Entries...>{});
        }

        static void destroyAll() {
            [&]<size_t... I>(std::index_sequence<I...>) { (Entries...[ORDER[COUNT - 1 - I]] ::destroy(), ...); }(std::index_sequence_for<Entries...>{});
        }

        static void ensureStorage() {
            (Entries::ensureStorage(), ...);
        }

        // Creates T and everything it depends on, across stages, if not created yet.
        template <typename T>
        static void createWithDeps() {
            if constexpr (indexOf<T>() == NOT_FOUND)
                Prev::template createWithDeps<T>();
            else {
                []<typename... D>(STypeList<D...>) { (createWithDeps<D>(), ...); }(typename SManagerDependencies<T>::Type{});
                Entries...[indexOf<T>()] ::create();
            }
        }

        static constexpr size_t NOT_FOUND = SIZE_MAX;
        static constexpr size_t COUNT     = sizeof...(Entries);

      private:
        struct SSortResult {
            std::array<size_t, COUNT> order   = {};
            bool                      acyclic = true;
        };

        template <typename T>
        static consteval size_t indexOf() {
            constexpr std::array<bool, COUNT> MATCHES = {std::is_same_v<T, typename Entries::Type>...};

            for (size_t i = 0; i < COUNT; ++i) {
                if (MATCHES[i])
                    return i;
            }

            return NOT_FOUND;
        }

        template <typename T>
        static consteval size_t occurrences() {
            return ((std::is_same_v<T, typename Entries::Type> ? 1 : 0) + ... + 0);
        }

        // index of a dependency inside this stage, NOT_FOUND if it lives in an earlier one.
        template <typename D>
        static consteval size_t dependencyIndex() {
            static_assert(contains<D>(), "Manager dependency is not registered in this or an earlier stage");
            return indexOf<D>();
        }

        template <typename E>
        static consteval auto dependencyIndices() {
            return
                []<typename... D>(STypeList<D...>) { return std::array<size_t, sizeof...(D)>{dependencyIndex<D>()...}; }(typename SManagerDependencies<typename E::Type>::Type{});
        }

        static consteval SSortResult sort() {
            std::array<std::array<bool, COUNT>, COUNT> dependsOn = {}; // [i][j]: i depends on j
            std::array<bool, COUNT>                    created   = {};
            SSortResult                                result;
            size_t                                     i = 0;

            (
                [&] {
                    for (const auto D : dependencyIndices<Entries>()) {
                        if (D != NOT_FOUND)
                            dependsOn[i][D] = true;
                    }

                    ++i;
                }(),
                ...);

            for (size_t count = 0; count < COUNT; ++count) {
                size_t next = NOT_FOUND;

                for (size_t candidate = 0; candidate < COUNT && next == NOT_FOUND; ++candidate) {
                    if (created[candidate])
                        continue;

                    bool ready = true;
                    for (size_t dep = 0; dep < COUNT; ++dep) {
                        if (dependsOn[candidate][dep] && !created[dep])
                            ready = false;
                    }

                    if (ready)
                        next = candidate;
                }

                if (next == NOT_FOUND) {
                    result.acyclic = false;
                    return result;
                }

                created[next]       = true;
                result.order[count] = next;
            }

            return result;
        }

        static constexpr SSortResult SORTED = sort();

        static_assert(((occurrences<typename Entries::Type>() == 1) && ...), "Manager registered more than once");
        static_assert(SORTED.acyclic, "Manager dependency cycle");

      public:
        static constexpr std::array<size_t, COUNT> ORDER = SORTED.order;
    };
}
