// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:significant reason:default

#include "qdesigner_dialogs.h"

#include <QtWidgets/qpushbutton.h>

#include <QtCore/qdir.h>
#include <QtCore/qfiledevice.h>
#include <QtCore/qpointer.h>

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

UnsavedFormsMessageBox::UnsavedFormsMessageBox(int count, QWidget *parent) :
    QMessageBox(QMessageBox::Warning, tr("Save Forms?"),
                tr("There are %n forms with unsaved changes. Do you want to review these changes before quitting?", "", count),
                QMessageBox::Cancel | QMessageBox::Discard | QMessageBox::Save, parent)
{
    setInformativeText(tr("If you do not review your documents, all your changes will be lost."));
    auto *discard = static_cast<QPushButton *>(button(QMessageBox::Discard));
    discard->setText(tr("Discard Changes"));
    auto *save = static_cast<QPushButton *>(button(QMessageBox::Save));
    save->setText(tr("Review Changes"));
    setDefaultButton(save);
}

QMessageBox::StandardButton UnsavedFormsMessageBox::execMessageBox(QWidget *parent, int count)
{
    auto *box = new UnsavedFormsMessageBox(count, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    return static_cast<QMessageBox::StandardButton>(box->exec());
}

RetrySaveFormMessageBox::RetrySaveFormMessageBox(const QString &fileName,
                                                 const QString &errorMessage,
                                                 QWidget *parent) :
    QMessageBox(QMessageBox::Warning, tr("Save Form?"), tr("Could not open file"),
                QMessageBox::NoButton, parent),
    m_retryButton(addButton(QMessageBox::Retry)),
    m_switchButton(addButton(tr("Select New File"), QMessageBox::AcceptRole)),
    m_cancelButton(addButton(QMessageBox::Cancel))
{
    setWindowModality(Qt::WindowModal);
    setInformativeText(tr("The file %1 could not be opened."
                          "\nReason: %2"
                          "\nWould you like to retry or select a different file?")
                               .arg(QDir::toNativeSeparators(fileName), errorMessage));
    m_retryButton->setDefault(true);
}

RetrySaveFormMessageBox::Result
    RetrySaveFormMessageBox::execMessageBox(QWidget *parent, const QString &fileName,
                                            const QString &errorMessage)
{
    QPointer<RetrySaveFormMessageBox> box(new RetrySaveFormMessageBox(fileName, errorMessage,
                                                                      parent));

    Result result = Result::Cancel;
    box->exec();
    if (!box.isNull()) {
        auto *clickedButton = box->clickedButton();
        if (clickedButton == box->m_retryButton)
            result = Result::Retry;
        else if (clickedButton == box->m_switchButton)
            result = Result::NewFile;
        box->deleteLater();
    }
    return result;
}

QT_END_NAMESPACE
