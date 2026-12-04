/*
    SPDX-FileCopyrightText: 2026 Joseph Crowell <joseph.w.crowell@gmail.com>
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QAction>
#include <QObject>
#include <QtQml/qqmlregistration.h>

namespace Konsole {
// The QActions behind the QML toolbar buttons, typed for QML tooling.
struct ActionForeign {
    Q_GADGET
    QML_FOREIGN(QAction)
    QML_NAMED_ELEMENT(QAction)
    QML_UNCREATABLE("Comes from the window's KXmlGui toolbars")
};
}
