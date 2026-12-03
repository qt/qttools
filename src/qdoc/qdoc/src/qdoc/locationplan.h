// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#ifndef LOCATIONPLAN_H
#define LOCATIONPLAN_H

#include <QtCore/qhash.h>
#include <QtCore/qstring.h>

#include <functional>
#include <map>
#include <optional>

QT_BEGIN_NAMESPACE

class Config;
class Node;
class Tree;
struct InclusionPolicy;
struct OutputConfiguration;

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
    using EntityLocations = QHash<const Node *, PublicationLocation>;

    LocationPlan(LocationRules rules, EntityLocations entities);

    [[nodiscard]] static LocationPlan build(LocationRules rules, const Tree *tree);
    [[nodiscard]] static LocationPlan buildPublished(LocationRules rules, const Tree *tree,
                                                     const InclusionPolicy &policy);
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
    EntityLocations m_entities;
    mutable QHash<const Node *, QString> m_fileBases;
};

class LocationPlanSet
{
public:
    [[nodiscard]] static LocationPlanSet build(const Config &config, const Tree *tree,
                                              const OutputConfiguration &output);
    void add(QString format, QString outputDir, LocationPlan plan);
    [[nodiscard]] const LocationPlan *plan(const QString &format) const;
    [[nodiscard]] std::optional<PublicationLocation> entity(const Node *node,
                                                           const QString &format,
                                                           const QString &relativeDir) const;

private:
    struct Publication
    {
        QString outputDir;
        LocationPlan plan;
    };
    std::map<QString, Publication> m_publications;
};

QT_END_NAMESPACE

#endif // LOCATIONPLAN_H
