// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <catch/catch.hpp>

#include <qdoc/locationplan.h>

#include <QtCore/qdir.h>

using namespace Qt::StringLiterals;

namespace {

// The lookup layer treats node addresses as opaque identities. These tokens
// need no Node implementation, tree, renderer, or files on disk.
const char targetToken = 0;
const char absentToken = 0;
const Node *const target = reinterpret_cast<const Node *>(&targetToken);
const Node *const absent = reinterpret_cast<const Node *>(&absentToken);

LocationPlan locations(const QString &path, const QString &fragment = {}, bool explicitUrl = false)
{
    return LocationPlan({}, { { target, { path, fragment, explicitUrl } } });
}

} // namespace

TEST_CASE("Publication links prefer the same format, then published HTML", "[locationplan]")
{
    const QString root = QDir::current().absoluteFilePath(u"nonexistent-publication"_s);
    LocationPlanSet plans;
    plans.add(u"HTML"_s, root + "/web/module"_L1, locations(u"type.html"_s, u"member"_s));
    plans.add(u"Markdown"_s, root + "/text/module"_L1,
              locations(u"reference/renamed.markdown"_s, u"md-member"_s));

    const auto sameFormat = plans.entity(target, u"Markdown"_s, root + "/text/module"_L1);
    REQUIRE(sameFormat);
    CHECK(sameFormat->href() == u"reference/renamed.markdown#md-member"_s);

    SECTION("An absent entity falls back to the HTML publication's actual directory")
    {
        plans.add(u"Markdown"_s, root + "/text/module"_L1, LocationPlan({}, {}));
        const auto fallback = plans.entity(target, u"Markdown"_s, root + "/text/module"_L1);
        REQUIRE(fallback);
        CHECK(fallback->href() == u"../../web/module/type.html#member"_s);
    }

    SECTION("An unpublished format can link to published HTML")
    {
        const auto fallback = plans.entity(target, u"Other"_s, root);
        REQUIRE(fallback);
        CHECK(fallback->href() == u"web/module/type.html#member"_s);
    }

    CHECK_FALSE(plans.entity(absent, u"Markdown"_s, root));
    CHECK_FALSE(plans.plan(u"Other"_s));
}

TEST_CASE("Missing publication locations never manufacture a URL", "[locationplan]")
{
    const auto plan = locations(u"page.md"_s);
    CHECK_FALSE(plan.entity(absent));
    CHECK(plan.documentLocation(absent).isEmpty());

    LocationPlanSet plans;
    plans.add(u"Markdown"_s, u"docs/text"_s, plan);
    CHECK_FALSE(plans.entity(target, u"HTML"_s, u"docs"_s));
    CHECK_FALSE(plans.entity(target, u"Other"_s, u"docs"_s));
    CHECK_FALSE(plans.entity(absent, u"Markdown"_s, u"docs"_s));
}

TEST_CASE("Planned URLs and literal fragments retain their spelling", "[locationplan]")
{
    const QString url = GENERATE(u"https://example.test/Api/Page.html#MixedCase"_s,
                                u"../upstream/type.html#member"_s,
                                u"#Literal-Fragment"_s);
    LocationPlanSet plans;
    plans.add(u"HTML"_s, u"irrelevant/html/directory"_s, locations(url, {}, true));
    const auto fallback = plans.entity(target, u"Markdown"_s, u"elsewhere"_s);
    REQUIRE(fallback);
    CHECK(fallback->href() == url);
}
