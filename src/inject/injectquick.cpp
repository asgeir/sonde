// The Qt Quick part of libsonde-inject (design 0117, decision 3): loaded only into a process
// that has Qt QML or Qt Quick already, before its first QML engine.

#include <sonde/qmltools.h>
#include <sonde/quickintegration.h>
#include <sonde/server.h>

/// @brief Installs the Qt Quick integration; libsonde-inject calls it once, before the server.
extern "C" __attribute__((visibility("default"))) void sondeInjectIntegration()
{
    Sonde::installQuickIntegration();
}

/// @brief Registers qml_eval, qml_binding and the QML window tools, as an application that
///        embeds Sonde does with installQmlTools().
extern "C" __attribute__((visibility("default"))) void sondeInjectTools(Sonde::Server &server)
{
    Sonde::installQmlTools(server);
}
