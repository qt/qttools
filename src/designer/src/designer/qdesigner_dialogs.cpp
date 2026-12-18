// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:significant reason:default

#include "qdesigner_dialogs.h"

#include <QtWidgets/qpushbutton.h>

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

CloseFormMessageBox::CloseFormMessageBox(QWidget *parent) :
    QMessageBox(QMessageBox::Information, tr("Save Form?"),
                tr("Do you want to save the changes to this document before closing?"),
                QMessageBox::Discard | QMessageBox::Cancel | QMessageBox::Save, parent)
{
    setInformativeText(tr("If you don't save, your changes will be lost."));
    setWindowModality(Qt::WindowModal);
    static_cast<QPushButton *>(button(QMessageBox::Save))->setDefault(true);
}

QMessageBox::StandardButton CloseFormMessageBox::execMessageBox(QWidget *parent)
{
    auto *box = new CloseFormMessageBox(parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    return static_cast<QMessageBox::StandardButton>(box->exec());
}

QT_END_NAMESPACE
