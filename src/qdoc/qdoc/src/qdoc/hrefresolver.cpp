// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "hrefresolver.h"

#ifdef QDOC_TEMPLATE_GENERATOR_ENABLED

#include "collectionnode.h"
#include "inclusionfilter.h"
#include "locationplan.h"
#include "outputcontext.h"
#include "qmltypenode.h"
#include "tree.h"

#include <QtCore/qdir.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

/*!
    \struct HrefResolverConfig
    \internal
    \brief Configuration for HrefResolver URL computation.

    The non-owning \c context pointer supplies the output directory and
    diagnostic gating used for cross-module prefixes and warnings. The
    non-owning \c plan pointer supplies every page name and anchor, so the
    resolver never derives a location of its own. Both must outlive the
    HrefResolver.

    The \c qmlTypeContextFn callback returns the current QML type
    being documented, enabling property inheritance resolution for
    abstract QML types. An empty callback disables this resolution.
    hrefForNode() prefers the \c relative page when it is a QML type,
    because that page is the member's rendered documentation owner and
    the callback may hold stale state from another generator.
*/

/*!
    \class HrefResolver
    \internal
    \brief Computes URLs for documentation nodes from the planned locations.

    Page names and anchors come from the LocationPlan the configuration
    names; this class adds the link policy on top: inclusion filtering,
    same-page suppression, the remapping of abstract QML type members onto
    the inheriting type's page, and the relative prefix that reaches
    another module's output directory.
*/

HrefResolver::HrefResolver(const HrefResolverConfig &config)
    : m_config(config)
{
}

/*!
    Returns the planned output file name for \a node: its explicit URL if
    one is set, otherwise the page name the LocationPlan assigned.
*/
QString HrefResolver::fileName(const Node *node) const
{
    return m_config.plan->fileName(node);
}

/*!
    Returns the planned anchor fragment for \a node, or an empty string for
    a page-level node or an anonymous shared comment.

    Headings and links both ask here, so the id a template emits for a
    member is the fragment every planned location names.
*/
QString HrefResolver::anchorForNode(const Node *node) const
{
    return LocationPlan::resolveFragment(node);
}

/*!
    Computes a relative URL for \a node, relative to \a relative.
    Returns the URL as a QString on success, or an HrefSuppressReason
    explaining why linking should be suppressed.

    External pages (declared via \c \\externalpage) pass through
    unchanged, since their URL points by design at a resource outside
    the current documentation set. Every other reference — including
    URLs loaded from a dependency's \c .index file or authored with an
    explicit \c \\url that names an absolute address such as
    \c https://doc.qt.io/... — is reduced to a bare filename stem and
    then prefixed with whatever relative path reaches the target
    module's output directory from the current page's output
    directory. The prefix is derived from OutputContext and the two
    nodes' trees, not from a hardcoded \c ../<module>/ pattern, so it
    comes out correct regardless of whether the qdocconf uses
    per-module subdirs, a format subdirectory, or both.
*/
HrefResult HrefResolver::hrefForNode(const Node *node, const Node *relative) const
{
    if (node == nullptr)
        return HrefSuppressReason::NullNode;

    const bool hasExplicitUrl = !node->url().isEmpty();
    if (hasExplicitUrl && node->isExternalPage())
        return node->url();

    // An explicit URL arrives with a directory prefix baked in by the
    // reader that produced it (qdocindexfiles prepends ../<module>/).
    // That prefix encodes one specific layout's depth assumption and
    // is wrong for any other layout, so discard it and recompute from
    // the current output paths below.
    QString fn = hasExplicitUrl ? node->url().section('/'_L1, -1) : QString();
    // Strip any anchor from an explicit URL: anchorForNode below is the
    // single source of truth for the final anchor. Without this, members
    // of cross-tree pages get the baked anchor preserved and a fresh
    // anchor appended, producing href values like
    // `qwindow.html#devicePixelRatio#devicePixelRatio`.
    if (hasExplicitUrl) {
        const qsizetype hashIndex = fn.indexOf('#'_L1);
        if (hashIndex >= 0)
            fn.truncate(hashIndex);
    }
    // A cross-module collection placeholder carries content authored in
    // another module; its location identity (tree()) points at the
    // consumer module, but its content-origin identity lives on the
    // resolvedPhysicalModuleName field set during mergeCollections.
    // Treat it the same as an index-loaded node: bypass InclusionFilter
    // and fire the cross-module prefix.
    const bool isCrossModulePlaceholder = node->isCollectionNode()
            && !static_cast<const CollectionNode *>(node)
                       ->resolvedPhysicalModuleName().isEmpty();
    const bool isLocal = !hasExplicitUrl && !node->isIndexNode() && !isCrossModulePlaceholder
            && (!relative || node->tree() == relative->tree());
    if (!hasExplicitUrl && !isLocal)
        fn = fileName(node);

    // Index-loaded nodes carry partial metadata (e.g., a placeholder
    // Doc), so InclusionFilter can reject upstream-published entities
    // on synthetic flags. Skip the check for them. Cross-module
    // collection placeholders share that semantic without the
    // isIndexNode flag, so admit them too.
    if (!node->isIndexNode() && !isCrossModulePlaceholder) {
        const NodeContext context = node->createContext();
        if (!InclusionFilter::isIncluded(m_config.inclusionPolicy, context))
            return HrefSuppressReason::ExcludedByPolicy;
    }

    const Node *publicationNode = node;
    if (!hasExplicitUrl && node->parent() && node->parent()->isQmlType()
        && node->parent()->isAbstract()) {
        // The legacy generators record the QML type they are generating in
        // Generator's mutable state and expose it through qmlTypeContextFn.
        // Template generators never establish that state, so prefer the
        // page being rendered when it is a QML type, and fall back to the
        // callback for contexts the callback owns (for instance legacy
        // cross-format runs).
        const QmlTypeNode *qmlContext = nullptr;
        if (relative && relative->isQmlType())
            qmlContext = static_cast<const QmlTypeNode *>(relative);
        else if (m_config.qmlTypeContextFn)
            qmlContext = m_config.qmlTypeContextFn();
        if (qmlContext) {
            if (qmlContext->inherits(node->parent())) {
                publicationNode = qmlContext;
                fn = fileName(qmlContext);
                // The plan gives a deprecated member an "-obsolete" suffix
                // so it resolves to the type's obsolete sub-page. The remap
                // above replaced that stem with the type's main page name,
                // so re-apply the suffix when the member is deprecated and
                // the target is a computed name rather than an explicit
                // \url.
                if (!node->isAggregate() && node->isDeprecated()
                        && qmlContext->url().isEmpty()) {
                    const QString ext = '.'_L1 + m_config.context->fileExtension;
                    fn.chop(ext.length());
                    fn += "-obsolete"_L1 + ext;
                }
            } else if (node->parent()->isInternal() && !m_config.context->noLinkErrors) {
                node->doc().location().warning(
                        u"Cannot link to property in internal type '%1'"_s
                                .arg(node->parent()->name()));
                return HrefSuppressReason::InternalAbstractQml;
            }
        }
    }

    std::optional<PublicationLocation> planned;
    if (isLocal) {
        planned = m_config.plan->entity(publicationNode);
        if (!planned && m_config.publications) {
            planned = m_config.publications->entity(
                    publicationNode, m_config.format, m_config.context->outputDir.path());
        }
        if (!planned)
            return HrefSuppressReason::Unpublished;
        fn = planned->path;
        if (publicationNode != node) {
            planned->fragment = anchorForNode(node);
            if (!node->isAggregate() && node->isDeprecated()) {
                const qsizetype dot = fn.lastIndexOf(u'.');
                if (dot >= 0)
                    fn.insert(dot, "-obsolete"_L1);
            }
        }
    }
    if (fn.isEmpty())
        return HrefSuppressReason::NoFileBase;

    QString link = fn;

    if (!node->isPageNode() || node->isPropertyGroup()) {
        QString ref = planned ? planned->fragment : anchorForNode(node);
        if (relative && fn == fileName(relative) && ref == anchorForNode(relative))
            return HrefSuppressReason::SameFileAnchor;

        link += '#'_L1;
        link += ref;
    }

    if (relative && (node != relative) && !node->isExternalPage()
        && (node->isIndexNode() || isCrossModulePlaceholder
            || node->tree() != relative->tree())) {
        link.prepend(crossModulePrefix(node, relative));
    }

    return link;
}

/*!
    \internal
    Returns a relative-path prefix (ending in \c /) that reaches \a
    target's output directory from \a source's output directory, or
    an empty string when the two share a directory.

    The current page's output directory is the OutputContext's \c
    outputDir. The target's output directory is derived by locating
    the current module's name as a segment in that path and swapping
    in the target module's name. If the current module's name isn't
    present — a flat layout where multiple modules render into the
    same directory — source and target share a directory and no
    prefix is needed.
*/
QString HrefResolver::crossModulePrefix(const Node *target, const Node *source) const
{
    const QString &sourceDir = m_config.context->outputDir.path();
    const QString currentSegment = '/'_L1 + source->tree()->physicalModuleName() + '/'_L1;
    const qsizetype moduleIndex = sourceDir.indexOf(currentSegment);
    if (moduleIndex < 0)
        return {};

    // Cross-module collection placeholders live in the consumer tree but
    // mirror content from another. Prefer the recorded upstream module
    // name so the computed prefix reflects the content origin instead of
    // the placeholder's location.
    QString targetModuleName;
    if (target->isCollectionNode()) {
        const auto *cn = static_cast<const CollectionNode *>(target);
        targetModuleName = cn->resolvedPhysicalModuleName();
    }
    if (targetModuleName.isEmpty())
        targetModuleName = target->tree()->physicalModuleName();
    const QString targetSegment = '/'_L1 + targetModuleName + '/'_L1;
    QString targetDir = sourceDir;
    targetDir.replace(moduleIndex, currentSegment.size(), targetSegment);

    const QString relPath = QDir(sourceDir).relativeFilePath(targetDir);
    if (relPath.isEmpty() || relPath == "."_L1)
        return {};
    return relPath + '/'_L1;
}

QT_END_NAMESPACE

#endif // QDOC_TEMPLATE_GENERATOR_ENABLED
