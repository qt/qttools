// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "locationplan.h"

#include "aggregate.h"
#include "collectionnode.h"
#include "config.h"
#include "functionnode.h"
#include "inclusionfilter.h"
#include "node.h"
#include "outputconfiguration.h"
#include "propertynode.h"
#include "textutils.h"
#include "tree.h"
#include "typedefnode.h"
#include "utilities.h"

#include <QtCore/qfileinfo.h>

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

/*!
    \struct LocationRules
    \internal
    \inmodule QDoc
    \brief Holds the configuration a format needs to name its published files.

    The rules are a value type captured once per format. They replace the
    generator statics that the legacy pipeline reads while rendering, so a
    location can be planned without a generator instance.
*/

/*!
    \variable LocationRules::fileExtension
    \brief The file extension, without a separator, that pages of this format use.
*/

/*!
    \variable LocationRules::project
    \brief The project identity used to prefix example page names.
*/

/*!
    \variable LocationRules::outputPrefixes
    \brief The configured \c{outputprefixes}, keyed by the \c CPP and \c QML genus names.

    QML pages default to the \c{qml-} prefix when the configuration names no
    QML prefix.
*/

/*!
    \variable LocationRules::outputSuffixes
    \brief The configured \c{outputsuffixes}, keyed by the \c CPP and \c QML genus names.
*/

/*!
    \struct PublicationLocation
    \internal
    \inmodule QDoc
    \brief Names where one entity is published in one format.
*/

/*!
    \variable PublicationLocation::path
    \brief The page path relative to the module's publication directory, or the explicit URL.
*/

/*!
    \variable PublicationLocation::fragment
    \brief The anchor within the page, without the \c{#} separator; empty for a page.
*/

/*!
    \variable PublicationLocation::explicitUrl
    \brief Whether \c path is an authored or imported URL that is used verbatim.

    An explicit URL is not split into a page and a fragment, so it survives
    unchanged however it was spelled.
*/

/*!
    \class LocationPlan
    \internal
    \inmodule QDoc
    \brief Plans where a tree's entities are published in one format, before rendering.

    A plan is built from a frozen tree and fixed LocationRules. It records a
    PublicationLocation for every entity it visits: the page that documents
    the entity and the fragment that marks it there. Exchange metadata and
    link resolution read the plan instead of asking a generator, so every
    consumer sees the same answer and the answer cannot drift while pages
    render.

    Entities that are not in the plan have no publication location.

    The plan is not thread-safe: file bases are memoized from const queries.
    Create one plan per thread or synchronize externally.
*/

/*!
    \typealias LocationPlan::FileBase
    \internal
    \brief A callback that returns a node's file name stem without extension.
*/

namespace {

QString genusKey(const Node *node)
{
    switch (node->genus()) {
    case Genus::QML:
        return u"QML"_s;
    case Genus::CPP:
        return u"CPP"_s;
    default:
        return {};
    }
}

/*
    The entity whose page and anchor \a node is documented under. A function
    that only exists to document a property resolves to that property, and a
    typedef that names an enum's underlying type resolves to that enum.
*/
const Node *locationTarget(const Node *node)
{
    if (node->isFunction()) {
        const auto *fn = static_cast<const FunctionNode *>(node);
        switch (fn->metaness()) {
        case Metaness::QmlSignal:
        case Metaness::QmlSignalHandler:
        case Metaness::QmlMethod:
            return node;
        default:
            break;
        }
        if (fn->isDtor())
            return node;
        if (const auto *p = fn->primaryAssociatedProperty(); p && fn->doc().isEmpty())
            return p;
        return node;
    }
    if (node->nodeType() == NodeType::Typedef) {
        const auto *tdef = static_cast<const TypedefNode *>(node);
        if (tdef->associatedEnum())
            return tdef->associatedEnum();
    }
    return node;
}

/*
    The anchor of \a node on its page, without a separator and without
    following redirects. Page-level entities have none.
*/
QString fragmentOf(const Node *node)
{
    switch (node->nodeType()) {
    case NodeType::Function: {
        const auto *fn = static_cast<const FunctionNode *>(node);
        switch (fn->metaness()) {
        case Metaness::QmlSignal:
            return node->name() + "-signal"_L1;
        case Metaness::QmlSignalHandler:
            return node->name() + "-signal-handler"_L1;
        case Metaness::QmlMethod: {
            QString ref = node->name() + "-method"_L1;
            if (fn->overloadNumber() > 0)
                ref += u'-' + QString::number(fn->overloadNumber());
            return ref;
        }
        default:
            if (fn->isDtor())
                return "dtor."_L1 + fn->name().mid(1);
            if (fn->overloadNumber() > 0)
                return TextUtils::cleanAnchorRef(fn->name()) + u'-'
                        + QString::number(fn->overloadNumber());
            return TextUtils::cleanAnchorRef(fn->name());
        }
    }
    /*
      Use node->name() instead of the file base as the latter is
      lower-case. For HTML anchors, we need to preserve the case.
    */
    case NodeType::Enum:
    case NodeType::QmlEnum:
        return node->name() + "-enum"_L1;
    case NodeType::Typedef:
    case NodeType::TypeAlias:
        return node->name() + "-typedef"_L1;
    case NodeType::Property:
        return node->name() + "-prop"_L1;
    case NodeType::SharedComment:
        if (!node->isPropertyGroup())
            return {};
        Q_FALLTHROUGH();
    case NodeType::QmlProperty:
        if (node->isAttached())
            return node->name() + "-attached-prop"_L1;
        return node->name() + "-prop"_L1;
    case NodeType::Variable:
        return node->name() + "-var"_L1;
    default:
        return {};
    }
}

} // namespace

/*!
    Reads the naming configuration from \a config for pages that use
    \a fileExtension.

    This mirrors the values Generator::initialize() stores in statics, so a
    plan built from these rules names files exactly as the legacy pipeline does.
*/
LocationRules LocationRules::fromConfig(const Config &config, const QString &fileExtension)
{
    LocationRules rules;
    rules.fileExtension = fileExtension;
    rules.project = config.get(CONFIG_PROJECT).asString();
    const QStringList prefixes = config.get(CONFIG_OUTPUTPREFIXES).asStringList();
    for (const QString &prefix : prefixes)
        rules.outputPrefixes[prefix] =
                config.get(CONFIG_OUTPUTPREFIXES + Config::dot + prefix).asString();
    if (!prefixes.contains(u"QML"_s))
        rules.outputPrefixes[u"QML"_s] = u"qml-"_s;
    const QStringList suffixes = config.get(CONFIG_OUTPUTSUFFIXES).asStringList();
    for (const QString &suffix : suffixes)
        rules.outputSuffixes[suffix] =
                config.get(CONFIG_OUTPUTSUFFIXES + Config::dot + suffix).asString();
    return rules;
}

/*!
    Returns the file name prefix for \a node. Only non-collection pages carry
    a prefix, so module and group pages keep their bare names.
*/
QString LocationRules::outputPrefix(const Node *node) const
{
    if (node->isPageNode() && !node->isCollectionNode())
        return outputPrefixes.value(genusKey(node));
    return {};
}

/*!
    Returns the file name suffix for \a node. Only pages carry a suffix.
*/
QString LocationRules::outputSuffix(const Node *node) const
{
    if (node->isPageNode())
        return outputSuffixes.value(genusKey(node));
    return {};
}

/*!
    Plans the locations of every entity in \a tree under \a rules.

    The walk covers the root namespace and its descendants, the tree's
    collection nodes, and its proxy aggregates, which is the same set the
    index export serializes. The tree is only read.
*/
LocationPlan LocationPlan::build(LocationRules rules, const Tree *tree)
{
    LocationPlan plan(std::move(rules));
    if (!tree)
        return plan;

    const std::function<void(const Node *)> walk = [&](const Node *node) {
        plan.record(node);
        if (!node->isAggregate())
            return;
        const auto *aggregate = static_cast<const Aggregate *>(node);
        for (const Node *child : aggregate->childNodes())
            walk(child);
    };
    walk(tree->root());
    for (const CNMap *collections : { &tree->groups(), &tree->modules(), &tree->qmlModules(),
                                      &tree->concepts() }) {
        for (auto it = collections->constBegin(); it != collections->constEnd(); ++it)
            plan.record(it.value());
    }
    for (const Node *proxy : tree->proxies())
        walk(proxy);
    return plan;
}

/*!
    Plans the entities whose pages are produced under \a policy. Exchange
    export uses build() instead: its compatibility inventory also includes
    entities that do not produce a local page.
*/
LocationPlan LocationPlan::buildPublished(LocationRules rules, const Tree *tree,
                                          const InclusionPolicy &policy)
{
    auto plan = build(std::move(rules), tree);
    for (auto it = plan.m_entities.begin(); it != plan.m_entities.end();) {
        const Node *target = locationTarget(it.key());
        const Node *page = target;
        if (!page->isPageNode() && !page->isCollectionNode())
            page = page->parent();

        bool published = page && page->parent() && page->isPageNode();
        for (const Node *n = target; published && n; n = n->parent()) {
            published = n->url().isNull() && !n->isIndexNode() && !n->isExternalPage()
                    && InclusionFilter::isIncluded(policy, n->createContext());
        }
        if (published && page->isCollectionNode()) {
            const auto *collection = static_cast<const CollectionNode *>(page);
            published = collection->wasSeen() || collection->isGenericCollection();
        } else if (published && (page->isClassNode() || page->isHeader() || page->isNamespace())) {
            published = page->docMustBeGenerated();
        }
        if (!published) {
            it = plan.m_entities.erase(it);
        } else {
            // fileName preserves an authored non-HTML page suffix, unlike
            // the historical exchange-index location algorithm.
            it.value() = { plan.fileName(target), resolveFragment(target), false };
            ++it;
        }
    }
    return plan;
}

/*!
    Builds plans for requested publications in \a output. The compatibility
    driver exposes only its selected legacy HTML publication as a fallback;
    historical template format aliases keep their own naming plans.
*/
LocationPlanSet LocationPlanSet::build(const Config &config, const Tree *tree,
                                      const OutputConfiguration &output)
{
    LocationPlanSet result;
    if (output.hasErrors())
        return result;
    const auto addPublication = [&](const QString &format, const QString &extension,
                                    const QString &directory) {
        result.add(format, directory,
                   LocationPlan::buildPublished(LocationRules::fromConfig(config, extension),
                                                tree, config.createInclusionPolicy()));
    };
    if (output.mode == OutputConfiguration::Mode::Compatibility) {
        if (config.getOutputFormats().contains(u"HTML"_s))
            addPublication(u"HTML"_s, u"html"_s, config.getOutputDir(u"HTML"_s));
    } else {
        for (const auto &format : output.formats) {
            if (format.requested)
                addPublication(format.format, format.fileExtension, output.destination(format));
        }
    }
    return result;
}

/*!
    Resolves the full document location of \a node from the caller's
    \a fileBase and \a fileExtension: the page file name followed by the
    anchor fragment for a member.

    This is the single home of the legacy location rules. A node with an
    explicit URL yields that URL. Members resolve through their parent's
    page, deprecated members through the obsolete sub-page, and functions
    that only document a property resolve to that property's anchor.
    Overloaded C++ and QML methods carry their overload number, as the
    rendered headings do, so a location names one overload and not the
    first one that shares the name. The fragment is the one
    resolveFragment() returns. Returns an empty string for an entity that
    has no page of its own.
*/
QString LocationPlan::resolveDocumentLocation(const Node *node, const FileBase &fileBase,
                                              const QString &fileExtension)
{
    if (node == nullptr)
        return QString();
    if (!node->url().isEmpty())
        return node->url();
    if (const Node *target = locationTarget(node); target != node)
        return resolveDocumentLocation(target, fileBase, fileExtension);

    QString parentName;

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

    if (node->parent()) {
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

    const QString fragment = fragmentOf(node);
    const QString anchorRef = fragment.isEmpty() ? QString() : u'#' + fragment;

    if (!node->isPageNode() && node->isDeprecated())
        parentName.replace(u'.' + fileExtension, "-obsolete."_L1 + fileExtension);

    return parentName.toLower() + anchorRef;
}

/*!
    Resolves the anchor fragment of \a node on its page, without the
    separator, following the same redirects as resolveDocumentLocation().
    Returns an empty string for an entity that is a page of its own or has
    no anchor, such as an anonymous shared comment.

    Rendered headings and planned locations both take their ids from here,
    so a link planned for an entity lands on the heading the page emits.
*/
QString LocationPlan::resolveFragment(const Node *node)
{
    if (node == nullptr)
        return QString();
    return fragmentOf(locationTarget(node));
}

/*!
    Returns the page path for the example source or image \a file.
*/
QString LocationPlan::exampleFile(const QString &file) const
{
    return Utilities::linkForExampleFile(file, m_rules.project, m_rules.fileExtension);
}

/*!
    Returns the file name stem of the page that documents \a node.

    A member resolves through its parent page. A deprecated member carries the
    \c{-obsolete} suffix because it is documented on the obsolete sub-page, as
    HtmlGenerator::fileBase() does. A stem already recorded on the node is
    reused; otherwise the stem is computed from the rules and memoized here
    without writing to the node.
*/
QString LocationPlan::fileBase(const Node *node) const
{
    const bool obsolete = !node->isAggregate() && node->isDeprecated();
    if (!node->isPageNode() && !node->isCollectionNode()) {
        node = node->parent();
        if (!node)
            return {};
    }

    QString result;
    if (node->hasFileNameBase()) {
        result = node->fileNameBase();
    } else if (const auto it = m_fileBases.constFind(node); it != m_fileBases.constEnd()) {
        result = it.value();
    } else {
        result = Utilities::computeFileBase(
                node, m_rules.project, [this](const Node *n) { return m_rules.outputPrefix(n); },
                [this](const Node *n) { return m_rules.outputSuffix(n); });
        m_fileBases.insert(node, result);
    }
    if (obsolete)
        result += "-obsolete"_L1;
    return result;
}

/*!
    Returns the file name of the page that documents \a node: its explicit
    URL if it has one, otherwise fileBase() with the format's extension.

    A text page whose name carries an explicit extension other than HTML
    keeps that extension, as Generator::fileName() does, so a page the author
    named with a suffix is written and linked under that suffix. Returns an
    empty string when the node has no file base.
*/
QString LocationPlan::fileName(const Node *node) const
{
    if (!node->url().isEmpty())
        return node->url();
    const QString base = fileBase(node);
    if (base.isEmpty())
        return {};
    if (node->isTextPageNode() && !node->isCollectionNode()) {
        const QString suffix = QFileInfo(node->name()).suffix();
        if (!suffix.isEmpty() && suffix != "html"_L1)
            return base + u'.' + suffix;
    }
    return base + u'.' + m_rules.fileExtension;
}

void LocationPlan::record(const Node *node)
{
    if (const auto location = compute(node))
        m_entities.insert(node, *location);
}

std::optional<PublicationLocation> LocationPlan::compute(const Node *node) const
{
    if (!node)
        return std::nullopt;
    if (!node->url().isEmpty())
        return PublicationLocation{ node->url(), {}, true };
    const QString href = resolveDocumentLocation(
            node, [this](const Node *n) { return fileBase(n); }, m_rules.fileExtension);
    if (href.isEmpty())
        return std::nullopt;
    const qsizetype hash = href.indexOf(u'#');
    if (hash < 0)
        return PublicationLocation{ href, {}, false };
    return PublicationLocation{ href.left(hash), href.mid(hash + 1), false };
}

QT_END_NAMESPACE
