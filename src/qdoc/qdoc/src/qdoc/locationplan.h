// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#ifndef LOCATIONPLAN_H
#define LOCATIONPLAN_H

#include <QtCore/qhash.h>
#include <QtCore/qstring.h>

#include <functional>
#include <optional>

QT_BEGIN_NAMESPACE

class Config;
class Node;
class Tree;

struct LocationRules
{
    QString fileExtension;
    QString project;
    QHash<QString, QString> outputPrefixes;
    QHash<QString, QString> outputSuffixes;

    [[nodiscard]] static LocationRules fromConfig(const Config &config,
                                                  const QString &fileExtension);
    [[nodiscard]] QString outputPrefix(const Node *node) const;
    [[nodiscard]] QString outputSuffix(const Node *node) const;
};

struct PublicationLocation
{
    QString path;
    QString fragment;
    bool explicitUrl = false;

    [[nodiscard]] QString href() const;
};

class LocationPlan
{
public:
    using FileBase = std::function<QString(const Node *)>;

    [[nodiscard]] static LocationPlan build(LocationRules rules, const Tree *tree);
    [[nodiscard]] static QString resolveDocumentLocation(const Node *node, const FileBase &fileBase,
                                                        const QString &fileExtension);
    [[nodiscard]] static QString resolveFragment(const Node *node);

    [[nodiscard]] const LocationRules &rules() const { return m_rules; }
    [[nodiscard]] qsizetype plannedCount() const { return m_entities.size(); }
    [[nodiscard]] std::optional<PublicationLocation> entity(const Node *node) const;
    [[nodiscard]] QString documentLocation(const Node *node) const;
    [[nodiscard]] QString exampleFile(const QString &file) const;
    [[nodiscard]] QString fileBase(const Node *node) const;
    [[nodiscard]] QString fileName(const Node *node) const;

private:
    explicit LocationPlan(LocationRules rules);
    void record(const Node *node);
    [[nodiscard]] std::optional<PublicationLocation> compute(const Node *node) const;

    LocationRules m_rules;
    QHash<const Node *, PublicationLocation> m_entities;
    mutable QHash<const Node *, QString> m_fileBases;
};

QT_END_NAMESPACE

#endif // LOCATIONPLAN_H
