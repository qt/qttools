// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtDesigner/qdesigner_components.h>
#include <QtDesigner/abstractformeditor.h>
#include <QtDesigner/abstractformwindow.h>
#include <QtDesigner/abstractformwindowmanager.h>
#include <QtDesigner/abstractintegration.h>
#include <QtDesigner/abstractmetadatabase.h>

#include <QtTest/QTest>

using namespace Qt::StringLiterals;

static const char formWithTabStops[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<ui version="4.0">
 <class>Form</class>
 <widget class="QWidget" name="Form">
  <widget class="QLineEdit" name="first"/>
  <widget class="QLineEdit" name="second"/>
 </widget>
 <tabstops>
  <tabstop>second</tabstop>
  <tabstop>first</tabstop>
 </tabstops>
 <resources/>
 <connections/>
</ui>
)";

static const char formWithoutTabStops[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<ui version="4.0">
 <class>Form</class>
 <widget class="QWidget" name="Form"/>
 <resources/>
 <connections/>
</ui>
)";

class tst_QDesignerResource : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void testTabStops();

private:
    QDesignerFormEditorInterface *m_core{};
};

void tst_QDesignerResource::initTestCase()
{
    m_core = QDesignerComponents::createFormEditor(nullptr);
    m_core->setIntegration(new QDesignerIntegration(m_core));
}

void tst_QDesignerResource::cleanupTestCase()
{
    delete m_core;
}

void tst_QDesignerResource::testTabStops()
{
    // QTBUG-153064: Tabstops were not cleared when loading a form without <tabstops>
    // into the same form window, stale pointers to widgets where left in QDesignerMetaDataBase.

    QDesignerFormWindowManagerInterface *fwm = m_core->formWindowManager();
    QDesignerFormWindowInterface *form = fwm->createFormWindow();
    QVERIFY(form != nullptr);
    QDesignerMetaDataBaseItemInterface *item = m_core->metaDataBase()->item(form);
    QVERIFY(item != nullptr);

    form->setContents(QString::fromUtf8(formWithTabStops));
    QCOMPARE(item->tabOrder().size(), 2);

    form->setContents(QString::fromUtf8(formWithoutTabStops));
    QVERIFY(item->tabOrder().isEmpty());

    form->setContents(QString::fromUtf8(formWithTabStops));
    QCOMPARE(item->tabOrder().size(), 2);

    fwm->removeFormWindow(form);
    delete form;
}

QTEST_MAIN(tst_QDesignerResource)

#include "tst_qdesignerresource.moc"
