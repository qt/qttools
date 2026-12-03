// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "locationplan.h"

#include <QtCore/qdir.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

LocationPlan::LocationPlan(LocationRules rules, EntityLocations entities)
    : m_rules(std::move(rules)), m_entities(std::move(entities))
{
}

LocationPlan::LocationPlan(LocationRules rules) : LocationPlan(std::move(rules), {}) { }

/*!
    Returns the planned location of \a node. Returns no value when the entity
    is not published; querying the plan never invents a publication location.
*/
std::optional<PublicationLocation> LocationPlan::entity(const Node *node) const
{
    if (const auto it = m_entities.constFind(node); it != m_entities.constEnd())
        return it.value();
    return std::nullopt;
}

QString PublicationLocation::href() const
{
    return explicitUrl || fragment.isEmpty() ? path : path + u'#' + fragment;
}

/*!
    Returns the location of \a node as one link target, or an empty string
    when the entity is not published. This is the form the index export writes.
*/
QString LocationPlan::documentLocation(const Node *node) const
{
    const auto location = entity(node);
    return location ? location->href() : QString();
}

/*!
    Adds a published \a format at \a outputDir, with its completed \a plan.
    Finish building the set before handing it to renderers.
*/
void LocationPlanSet::add(QString format, QString outputDir, LocationPlan plan)
{
    m_publications.insert_or_assign(std::move(format),
                                   Publication{ std::move(outputDir), std::move(plan) });
}

const LocationPlan *LocationPlanSet::plan(const QString &format) const
{
    const auto it = m_publications.find(format);
    return it == m_publications.end() ? nullptr : &it->second.plan;
}

/*!
    Resolves \a node in \a format, then in published HTML. The result is relative
    to \a relativeDir. Explicit URLs retain their original spelling. Neither
    lookup nor path relativization requires output files to exist.
*/
std::optional<PublicationLocation> LocationPlanSet::entity(const Node *node,
                                                          const QString &format,
                                                          const QString &relativeDir) const
{
    const auto lookup = [&](const QString &candidate) -> std::optional<PublicationLocation> {
        const auto it = m_publications.find(candidate);
        if (it == m_publications.end())
            return std::nullopt;
        auto location = it->second.plan.entity(node);
        if (location && !location->explicitUrl) {
            const QString path = QDir(it->second.outputDir).absoluteFilePath(location->path);
            location->path = QDir(relativeDir).relativeFilePath(path);
        }
        return location;
    };
    if (auto location = lookup(format))
        return location;
    return format == "HTML"_L1 ? std::nullopt : lookup(u"HTML"_s);
}

QT_END_NAMESPACE
