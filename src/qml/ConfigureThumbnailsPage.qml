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

// The Configure dialog's Thumbnails page (ThumbnailsSettings.ui).
DialogPage {
    id: root

    required property SettingsEditor settings

    title: KI18n.i18nc("@title Preferences page name", "Thumbnails")
    iconName: "image-jpeg"

    component Setting: SettingCheckBox {
        settings: root.settings
    }

    GridLayout {
        Layout.fillWidth: true
        columns: 2

        Setting {
            Layout.columnSpan: 2
            setting: "EnableThumbnails"
            text: KI18n.i18n("Enable thumbnails generation")
        }
        QQC2.Label {
            Layout.alignment: Qt.AlignRight
            text: KI18n.i18n("Size:")
        }
        SettingSpinBox {
            settings: root.settings
            setting: "ThumbnailSize"
            from: 16
            to: 1024
            suffix: KI18n.i18n("px")
        }
        QQC2.Label {
            Layout.columnSpan: 2
            Layout.fillWidth: true
            Layout.preferredWidth: Kirigami.Units.gridUnit * 20
            wrapMode: Text.WordWrap
            textFormat: Text.RichText
            text: KI18n.i18n("<html><head/><body><p>To use this feature, enable <span style=\" font-weight:600;\">Mouse-&gt;Miscellaneous-&gt;Underline files</span> in your profile settings.</p></body></html>")
        }
        QQC2.Label {
            Layout.alignment: Qt.AlignRight
            text: KI18n.i18n("Activation:")
        }
        QQC2.Label {
            text: KI18n.i18n("Mouse hover plus")
        }
        Item {}
        Setting {
            setting: "ThumbnailShift"
            text: KI18n.i18n("Shift")
        }
        Item {}
        Setting {
            setting: "ThumbnailAlt"
            text: KI18n.i18n("Alt")
        }
        Item {}
        Setting {
            setting: "ThumbnailCtrl"
            text: KI18n.i18n("Ctrl")
        }
    }

    Item {
        Layout.fillHeight: true
    }
}
