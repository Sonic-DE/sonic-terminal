
kcoreaddons_add_plugin(konsole_sshmanagerplugin
SOURCES
    sshmanagerplugin.cpp
    sshmanagerbackend.cpp
    sshmanagermodel.cpp
    sshmanagerfiltermodel.cpp
INSTALL_NAMESPACE
    "konsoleplugins"
)

qt_add_resources(konsole_sshmanagerplugin "sshmanagerpanel"
    PREFIX "/org/sonicde/terminal/plugins/sshmanager"
    FILES SSHManagerPanel.qml
)

configure_file(konsole_sshmanager.in.json konsole_sshmanager.json)
target_link_libraries(konsole_sshmanagerplugin
    konsoleprivate
    konsoleapp
)
