// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#ifndef QDOC_HREFRESOLVER_H
#define QDOC_HREFRESOLVER_H

#ifdef QDOC_TEMPLATE_GENERATOR_ENABLED

#include "inclusionpolicy.h"

#include <QtCore/qstring.h>

#include <functional>
#include <variant>

QT_BEGIN_NAMESPACE

class LocationPlan;
class LocationPlanSet;
class Node;
class QmlTypeNode;
struct OutputContext;

enum class HrefSuppressReason {
    NullNode,
    NoFileBase,
    ExcludedByPolicy,
    InternalAbstractQml,
    SameFileAnchor,
    Unpublished,
};

using HrefResult = std::variant<QString, HrefSuppressReason>;

struct HrefResolverConfig
{
    const OutputContext *context{nullptr};
    const LocationPlan *plan{nullptr};
    const LocationPlanSet *publications{nullptr};
    QString format;
    InclusionPolicy inclusionPolicy;
    std::function<const QmlTypeNode *()> qmlTypeContextFn;
};

class HrefResolver
{
public:
    explicit HrefResolver(const HrefResolverConfig &config);

    [[nodiscard]] HrefResult hrefForNode(const Node *node, const Node *relative) const;
    [[nodiscard]] QString anchorForNode(const Node *node) const;
    [[nodiscard]] QString fileName(const Node *node) const;

private:
    [[nodiscard]] QString crossModulePrefix(const Node *target, const Node *source) const;

    HrefResolverConfig m_config;
};

QT_END_NAMESPACE

#endif // QDOC_TEMPLATE_GENERATOR_ENABLED

#endif // QDOC_HREFRESOLVER_H
