/*
    SPDX-FileCopyrightText: 2008 Robert Knight <robertknight@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// Own
#include "session/SessionManagerTest.h"

// KDE
#include <QTest>
#include <Sonic/Logging/Log>

using namespace Konsole;

void SessionManagerTest::testWarnNotImplemented()
{
    sonicWarning() << "SessionManager tests not implemented";
}

void SessionManagerTest::init()
{
}

void SessionManagerTest::cleanup()
{
}

QTEST_MAIN_CORE(SessionManagerTest)

#include "moc_SessionManagerTest.cpp"
