#pragma once

#include <hyprutils/animation/AnimationManager.hpp>
#include <hyprutils/animation/AnimatedVariable.hpp>

#include "../defines.hpp"
#include "../helpers/AnimatedVariable.hpp"
#include "../desktop/DesktopTypes.hpp"
#include "../helpers/time/Timer.hpp"
#include "../eventLoop/EventLoopTimer.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace EventLoop {
    class CEventLoopManager;
}

namespace Animation {

    class CHyprAnimationManager : public Hyprutils::Animation::CAnimationManager, public Core::Manager<EventLoop::CEventLoopManager> {
      public:
        CHyprAnimationManager();

        void         tick();
        void         frameTick();
        void         requestTick();
        virtual void scheduleTick();
        virtual void onTicked();

        // Reset tick state after session changes (suspend/wake, lock/unlock)
        void resetTickState();

        using SAnimationPropertyConfig = Hyprutils::Animation::SAnimationPropertyConfig;
        template <Animable VarType>
        void createAnimation(const VarType& v, PHLANIMVAR<VarType>& pav, SP<SAnimationPropertyConfig> pConfig, eAVarDamagePolicy policy) {
            constexpr const eAnimatedVarType EAVTYPE = typeToeAnimatedVarType<VarType>;
            pav                                      = makeUnique<CAnimatedVariable<VarType>>();

            pav->create2(EAVTYPE, sc<Hyprutils::Animation::CAnimationManager*>(this), pav, v);
            pav->setConfig(pConfig);
            pav->m_Context.eDamagePolicy = policy;
        }

        template <Animable VarType>
        void createAnimation(const VarType& v, PHLANIMVAR<VarType>& pav, SP<SAnimationPropertyConfig> pConfig, PHLWINDOW pWindow, eAVarDamagePolicy policy) {
            createAnimation(v, pav, pConfig, policy);
            pav->m_Context.pWindow = pWindow;
        }
        template <Animable VarType>
        void createAnimation(const VarType& v, PHLANIMVAR<VarType>& pav, SP<SAnimationPropertyConfig> pConfig, PHLWINDOW pWindow, SP<IHyprWindowDecoration> pDecoration,
                             eAVarDamagePolicy policy) {
            createAnimation(v, pav, pConfig, pWindow, policy);
            pav->m_Context.pDecoration = pDecoration;
        }
        template <Animable VarType>
        void createAnimation(const VarType& v, PHLANIMVAR<VarType>& pav, SP<SAnimationPropertyConfig> pConfig, PHLWORKSPACE pWorkspace, eAVarDamagePolicy policy) {
            createAnimation(v, pav, pConfig, policy);
            pav->m_Context.pWorkspace = pWorkspace;
        }
        template <Animable VarType>
        void createAnimation(const VarType& v, PHLANIMVAR<VarType>& pav, SP<SAnimationPropertyConfig> pConfig, PHLLS pLayer, eAVarDamagePolicy policy) {
            createAnimation(v, pav, pConfig, policy);
            pav->m_Context.pLayer = pLayer;
        }

        std::string                    styleValidInConfigVar(const std::string&, const std::string&);

        SP<EventLoop::CEventLoopTimer> m_animationTimer;

        float                          m_lastTickTimeMs;

      private:
        bool   m_tickScheduled       = false;
        bool   m_manualTickRequested = false;
        bool   m_lastTickValid       = false;
        CTimer m_lastTickTimer;
    };

    UP<CHyprAnimationManager>& mgr();
}
