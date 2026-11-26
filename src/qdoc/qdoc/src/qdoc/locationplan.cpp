// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "locationplan.h"

#include "functionnode.h"
#include "node.h"
#include "propertynode.h"
#include "textutils.h"
#include "typedefnode.h"

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

/*!
    \class LocationPlan
    \internal
    \inmodule QDoc
    \brief Resolves where a documented entity is published, independently of any generator.

    The location rules used to live in Generator, which tied every consumer
    of a page path or anchor to a live generator instance. They now live
    here, parameterized on the caller's file base and extension, so exchange
    metadata and link resolution can share them with the legacy generators.
*/

/*!
    \typealias LocationPlan::FileBase
    \internal
    \brief A callback that returns a node's file name stem without extension.
*/

/*!
    Resolves the full document location of \a node from the caller's
    \a fileBase and \a fileExtension: the page file name followed by the
    anchor fragment for a member.

    This is the single home of the legacy location rules. A node with an
    explicit URL yields that URL. Members resolve through their parent's
    page, deprecated members through the obsolete sub-page, and functions
    that only document a property resolve to that property's anchor.
    Returns an empty string for an entity that has no page of its own.
*/
QString LocationPlan::resolveDocumentLocation(const Node *node, const FileBase &fileBase,
                                              const QString &fileExtension)
{
    if (node == nullptr)
        return QString();
    if (!node->url().isEmpty())
        return node->url();

    QString parentName;
    QString anchorRef;

    if (node->isNamespace()) {
        /*
          The root namespace has no name - check for this before creating
          an attribute containing the location of any documentation.
        */
        if (!fileBase(node).isEmpty())
            parentName = fileBase(node) + QLatin1Char('.') + fileExtension;
        else
            return QString();
    } else if (node->isQmlType()) {
        return fileBase(node) + QLatin1Char('.') + fileExtension;
    } else if (node->isTextPageNode() || node->isCollectionNode()) {
        parentName = fileBase(node) + QLatin1Char('.') + fileExtension;
    } else if (fileBase(node).isEmpty())
        return QString();

    Node *parentNode = nullptr;

    if ((parentNode = node->parent())) {
        // use the parent's name unless the parent is the root namespace
        if (!node->parent()->isNamespace() || !node->parent()->name().isEmpty())
            parentName = resolveDocumentLocation(node->parent(), fileBase, fileExtension);
    }

    switch (node->nodeType()) {
    case NodeType::Class:
    case NodeType::Struct:
    case NodeType::Union:
    case NodeType::Namespace:
    case NodeType::Proxy:
        parentName = fileBase(node) + QLatin1Char('.') + fileExtension;
        break;
    case NodeType::Function: {
        const auto *fn = static_cast<const FunctionNode *>(node);
        switch (fn->metaness()) {
        case Metaness::QmlSignal:
            anchorRef = QLatin1Char('#') + node->name() + "-signal";
            break;
        case Metaness::QmlSignalHandler:
            anchorRef = QLatin1Char('#') + node->name() + "-signal-handler";
            break;
        case Metaness::QmlMethod:
            anchorRef = QLatin1Char('#') + node->name() + "-method";
            break;
        default:
            if (fn->isDtor())
                anchorRef = "#dtor." + fn->name().mid(1);
            else if (const auto *p = fn->primaryAssociatedProperty(); p && fn->doc().isEmpty())
                return resolveDocumentLocation(p, fileBase, fileExtension);
            else if (fn->overloadNumber() > 0)
                anchorRef = QLatin1Char('#') + TextUtils::cleanAnchorRef(fn->name())
                        + QLatin1Char('-') + QString::number(fn->overloadNumber());
            else
                anchorRef = QLatin1Char('#') + TextUtils::cleanAnchorRef(fn->name());
            break;
        }
        break;
    }
    /*
      Use node->name() instead of fileBase(node) as
      the latter returns the name in lower-case. For
      HTML anchors, we need to preserve the case.
    */
    case NodeType::Enum:
    case NodeType::QmlEnum:
        anchorRef = QLatin1Char('#') + node->name() + "-enum";
        break;
    case NodeType::Typedef: {
        const auto *tdef = static_cast<const TypedefNode *>(node);
        if (tdef->associatedEnum())
            return resolveDocumentLocation(tdef->associatedEnum(), fileBase, fileExtension);
    } Q_FALLTHROUGH();
    case NodeType::TypeAlias:
        anchorRef = QLatin1Char('#') + node->name() + "-typedef";
        break;
    case NodeType::Property:
        anchorRef = QLatin1Char('#') + node->name() + "-prop";
        break;
    case NodeType::SharedComment: {
        if (!node->isPropertyGroup())
            break;
    } Q_FALLTHROUGH();
    case NodeType::QmlProperty:
        if (node->isAttached())
            anchorRef = QLatin1Char('#') + node->name() + "-attached-prop";
        else
            anchorRef = QLatin1Char('#') + node->name() + "-prop";
        break;
    case NodeType::Variable:
        anchorRef = QLatin1Char('#') + node->name() + "-var";
        break;
    case NodeType::QmlType:
    case NodeType::Page:
    case NodeType::Group:
    case NodeType::HeaderFile:
    case NodeType::Module:
    case NodeType::QmlModule: {
        parentName = fileBase(node);
        parentName.replace(QLatin1Char('/'), QLatin1Char('-'))
                .replace(QLatin1Char('.'), QLatin1Char('-'));
        parentName += QLatin1Char('.') + fileExtension;
    } break;
    default:
        break;
    }

    if (!node->isPageNode() && node->isDeprecated())
        parentName.replace(u'.' + fileExtension, "-obsolete."_L1 + fileExtension);

    return parentName.toLower() + anchorRef;
}

QT_END_NAMESPACE
