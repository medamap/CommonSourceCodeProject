// TEM-0291: the in-app dialogs of the Host > Input items.
//
// The implementation of the two dialogs (the state machine of the item
// "Joystick To Keyboard" and the state machine of the items "Joystick #1"
// and "Joystick #2") is inline in the header `mac_input_dialogs.hpp`.
//
// The reason is the build of the apps: the list of the translation units is
// explicit (`tools/neocscp/mac_app_bundle.py`, MAC_CPP_SOURCES) and the
// scope of this ticket is `NeoCSCP/platform/mac/**` only, so a new
// translation unit could not be added to the build.  This file therefore
// carries no code; it is kept as the place of the implementation of the
// dialogs.
#include "mac_input_dialogs.hpp"
