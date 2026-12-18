// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:significant reason:default

#include "qdesigner_dialogs.h"

#include <QtCore/qdir.h>
#include <QtCore/qfiledevice.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

CannotWriteFormMessageBox::CannotWriteFormMessageBox(const QFileDevice &file,
                                                     QWidget *parent) :
    QMessageBox(QMessageBox::Warning, tr("Save Form"),
                tr("Could not write file"), QMessageBox::Cancel, parent)
{
    setWindowModality(Qt::WindowModal);
    setInformativeText(tr("It was not possible to write the file %1 to disk."
                          "\nReason: %2")
                               .arg(QDir::toNativeSeparators(file.fileName()),
                                    file.errorString()));
}

QT_END_NAMESPACE
