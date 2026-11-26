// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#ifndef LOCATIONPLAN_H
#define LOCATIONPLAN_H

#include <QtCore/qstring.h>

#include <functional>

QT_BEGIN_NAMESPACE

class Node;

class LocationPlan
{
public:
    using FileBase = std::function<QString(const Node *)>;

    [[nodiscard]] static QString resolveDocumentLocation(const Node *node, const FileBase &fileBase,
                                                        const QString &fileExtension);
};

QT_END_NAMESPACE

#endif // LOCATIONPLAN_H
