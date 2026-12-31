#pragma once

#include "../macros/Class.hpp"
#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Bell {

    class IBellImpl;

    class CBellPlayer : public Core::Manager<> {
      public:
        CBellPlayer();
        ~CBellPlayer() = default;

        NON_MOVABLE(CBellPlayer);

        void play() const;

      private:
        UP<IBellImpl> m_impl = nullptr;
    };

    UP<CBellPlayer>& player();
};
