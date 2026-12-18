// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:significant reason:default

#ifndef QDESIGNER_DIALOGS_H
#define QDESIGNER_DIALOGS_H

#include <QtWidgets/qmessagebox.h>

QT_FORWARD_DECLARE_CLASS(QFileDevice)

QT_BEGIN_NAMESPACE

class CannotWriteFormMessageBox : public QMessageBox
{
    Q_OBJECT
public:
    explicit CannotWriteFormMessageBox(const QFileDevice &file, QWidget *parent);
};

QT_END_NAMESPACE

#endif // QDESIGNER_DIALOGS_H
