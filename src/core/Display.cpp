#include "Display.hpp"

UP<Core::CDisplay>& Core::display() {
    static UP<CDisplay> p;
    return p;
}
