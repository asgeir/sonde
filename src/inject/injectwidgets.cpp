// The widgets part of libsonde-inject (design 0117, decision 3): loaded only into a process
// that has Qt Widgets already.

#include <sonde/widgetsintegration.h>

/// @brief Installs the widgets integration; libsonde-inject calls it once, before the server.
extern "C" __attribute__((visibility("default"))) void sondeInjectIntegration()
{
    Sonde::installWidgetsIntegration();
}
