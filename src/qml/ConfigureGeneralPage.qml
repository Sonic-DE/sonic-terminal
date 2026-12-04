/*
    SPDX-FileCopyrightText: 2026 Joseph Crowell <joseph.w.crowell@gmail.com>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import org.kde.desktop as QQC2
import org.kde.ki18n
import org.kde.kirigami as Kirigami
import org.sonicde.terminal

// The Configure dialog's General page (GeneralSettings.ui).
DialogPage {
    id: root

    required property SettingsEditor settings
    // The progress check box needs D-Bus (HAVE_DBUS).
    property bool hasDBus: true

    title: KI18n.i18nc("@title Preferences page name", "General")
    iconName: "utilities-terminal"

    component SectionLabel: QQC2.Label {
        Layout.alignment: Qt.AlignRight
    }
    component Setting: SettingCheckBox {
        settings: root.settings
    }

    GridLayout {
        Layout.fillWidth: true
        columns: 2

        SectionLabel {
            text: KI18n.i18n("Process and window:")
        }
        Setting {
            setting: "RememberWindowSize"
            text: KI18n.i18n("Remember window size")
            toolTip: KI18n.i18n("If enabled, profile settings will be ignored")
        }
        Item {}
        Setting {
            setting: "UseSingleInstance"
            text: KI18n.i18n("Run all Konsole windows in a single process")
            toolTip: KI18n.i18n("When launching Konsole re-use existing process if possible")
        }
        Item {}
        Setting {
            setting: "AllowMenuAccelerators"
            text: KI18n.i18n("Enable menu accelerators")
        }
        Item {}
        Setting {
            setting: "ShowWindowTitleOnTitleBar"
            text: KI18n.i18n("Show window title on the titlebar")
        }
        Item {}
        Setting {
            setting: "RemoveWindowTitleBarAndFrame"
            text: KI18n.i18n("Remove window titlebar and frame")
        }
        Item {}
        Setting {
            setting: "FocusFollowsMouse"
            text: KI18n.i18n("Focus terminals when the mouse pointer is moved over them")
        }
        Item {}
        Setting {
            setting: "EnableSecuritySensitiveDBusAPI"
            text: KI18n.i18n("Enable the security sensitive parts of the DBus API")
        }
        Item {}
        Setting {
            setting: "ForceNewTabs"
            text: KI18n.i18n("Force new tabs")
        }
        Item {
            visible: root.hasDBus
        }
        Setting {
            setting: "ShowProgressInTaskBar"
            text: KI18n.i18n("Show progress in taskbar")
            visible: root.hasDBus
        }

        Item {
            Layout.columnSpan: 2
            Layout.preferredHeight: Kirigami.Units.gridUnit
        }

        SectionLabel {
            text: KI18n.i18nc("@item:intext Search options", "Search:")
        }
        Setting {
            setting: "SearchCaseSensitive"
            text: KI18n.i18n("Case sensitive")
            toolTip: KI18n.i18n("Sets whether the search is case sensitive")
        }
        Item {}
        Setting {
            setting: "SearchRegExpression"
            text: KI18n.i18n("Match using regular expressions")
        }
        Item {}
        Setting {
            setting: "SearchHighlightMatches"
            text: KI18n.i18n("Highlight all matches")
        }
        Item {}
        Setting {
            setting: "SearchReverseSearch"
            text: KI18n.i18n("Search backwards")
            toolTip: KI18n.i18n("Sets whether search should start from the bottom")
        }
        Item {}
        Setting {
            setting: "SearchNoWrap"
            text: KI18n.i18n("No wrap")
            toolTip: KI18n.i18n("Sets whether search should stop instead of wrapping")
        }

        Item {
            Layout.columnSpan: 2
            Layout.preferredHeight: Kirigami.Units.gridUnit
        }

        SectionLabel {
            text: KI18n.i18n("Notifications:")
        }
        QQC2.Button {
            objectName: "enableAllMessagesButton"
            text: KI18n.i18n("Enable all \"Don't Ask Again\" messages")
            onClicked: DialogHelpers.enableAllMessages()
            QQC2.ToolTip.text: KI18n.i18n("All dialogs will be shown again")
            QQC2.ToolTip.visible: hovered
            QQC2.ToolTip.delay: Application.styleHints.mousePressAndHoldInterval
        }
    }

    Item {
        Layout.fillHeight: true
    }
}
