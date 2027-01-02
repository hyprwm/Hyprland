#pragma once

#include <list>
#include "../defines.hpp"
#include "../helpers/WLClasses.hpp"
#include "../helpers/signal/Signal.hpp"
#include "TextInput.hpp"
#include "InputMethodPopup.hpp"
#include <any>

namespace Input {
    class CInputManager;
}
namespace Render {
    class IHyprRenderer;
}
class CTextInputV1;
class CInputMethodV2;

class CInputMethodRelay {
  public:
    CInputMethodRelay();

    void               onNewIME(SP<CInputMethodV2>);
    void               onNewTextInput(WP<CTextInputV3> tiv3);
    void               onNewTextInput(WP<CTextInputV1> pTIV1);

    void               activateIME(CTextInput* pInput, bool shouldCommit = true);
    void               deactivateIME(CTextInput* pInput, bool shouldCommit = true);
    void               commitIMEState(CTextInput* pInput);
    void               removeTextInput(CTextInput* pInput);

    void               onKeyboardFocus(SP<CWLSurfaceResource>);

    CTextInput*        getFocusedTextInput();

    void               removePopup(CInputPopup*);

    CInputPopup*       popupFromCoords(const Vector2D& point);
    CInputPopup*       popupFromSurface(const SP<CWLSurfaceResource> surface);

    void               updateAllPopups();

    WP<CInputMethodV2> m_inputMethod;

  private:
    void                         enterTextInputsForSurface(SP<CWLSurfaceResource> pSurface);
    void                         watchSurfaceMap(SP<CWLSurfaceResource> pSurface);

    std::vector<UP<CTextInput>>  m_textInputs;
    std::vector<UP<CInputPopup>> m_inputMethodPopups;

    WP<CWLSurfaceResource>       m_lastKbFocus;

    struct {
        CHyprSignalListener newTIV3;
        CHyprSignalListener newTIV1;
        CHyprSignalListener newIME;
        CHyprSignalListener commitIME;
        CHyprSignalListener destroyIME;
        CHyprSignalListener newPopup;
        CHyprSignalListener keyboardFocus;
        CHyprSignalListener surfaceMap;
    } m_listeners;

    friend class Render::IHyprRenderer;
    friend class Input::CInputManager;
    friend class CTextInputV1ProtocolManager;
    friend class CTextInput;
};
