// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "messages.h"

#include <QtGui/qkeysequence.h>

#include <QtCore/qcoreapplication.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

QString msgAppName()
{
    return QCoreApplication::translate("MainWindow", "Qt Assistant");
}

QString msgCopyLinkLocation()
{
    return QCoreApplication::translate("HelpViewer", "Copy &Link Location");
}

QString msgOpenLink()
{
    return QCoreApplication::translate("HelpViewer", "Open Link");
}

QString msgOpenLinkInNewPage()
{
    return QCoreApplication::translate("HelpViewer", "Open Link in New Page");
}

QString msgOpenLinkInNewTab()
{
    return QCoreApplication::translate("HelpViewer", "Open Link in New Tab");
}

// Message with tab-separated hint to achieve alignment in the search window context menu
QString msgOpenLinkInNewTabLMB()
{
    //: "Open Link in New Tab" with a hint "CTRL+Left Mouse button".
    //: %1 is the tab separator, %2 CTRL key native name with trailing '+'
    return QCoreApplication::translate("HelpViewer", "Open Link in New Tab%1%2LMB")
            .arg("\t"_L1).arg(QKeySequence{Qt::CTRL}.toString(QKeySequence::NativeText));
}

QT_END_NAMESPACE
