{#-
Copyright (C) 2026 The Qt Company Ltd.
SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
-#}
{% include "partials/md/nav.md" %}
# {{ fullTitle }}

{% if default(brief, "") != "" %}
{{ brief }}

{% endif %}
{% if hasQmlType %}
| | |
| --- | --- |
{% if existsIn(qmlType, "importStatement") %}| Import Statement | `{{ qmlType.importStatement }}` |
{% endif %}{% if existsIn(qmlType, "inherits") %}| Inherits | {% if qmlType.inherits.href != "" %}[{{ qmlType.inherits.name }}]({{ qmlType.inherits.href }}){% else %}{{ qmlType.inherits.name }}{% endif %} |
{% endif %}{% if existsIn(qmlType, "inheritedBy") %}| Inherited By | {% for sub in qmlType.inheritedBy %}{% if not loop.is_first %}, {% endif %}{% if sub.href != "" %}[{{ sub.name }}]({{ sub.href }}){% else %}{{ sub.name }}{% endif %}{% endfor %} |
{% endif %}{% if existsIn(qmlType, "nativeType") %}| In C++ | {% if qmlType.nativeType.href != "" %}[{{ qmlType.nativeType.name }}]({{ qmlType.nativeType.href }}){% else %}{{ qmlType.nativeType.name }}{% endif %} |
{% endif %}{% if qmlType.isSingleton %}| Status | Singleton |
{% endif %}
{% endif %}

{% if status.id == "deprecated" %}
**This {{ typeNoun }} is deprecated{% if default(deprecatedSince, "") != "" %}{{ " " }}since {{ deprecatedSinceQualified }}{% endif %}. We strongly advise against using it in new code.**{% if length(default(deprecationNote, [])) > 0 %}
    {{- " " }}{% set note = deprecationNote %}
    {% include "partials/md/deprecation_note.md" %}
{% endif %}{{ "" }}

{% else if status.id == "active" and default(deprecatedSince, "") != "" %}
This {{ typeNoun }} is scheduled for deprecation in version {{ deprecatedSince }}.{% if length(default(deprecationNote, [])) > 0 %}
    {{- " " }}{% set note = deprecationNote %}
    {% include "partials/md/deprecation_note.md" %}
{% endif %}{{ "" }}

{% endif %}
{% if hasQmlType %}{% if qmlType.isSingleton %}
> **Note:** This type is a QML singleton. The type isn't creatable and only a single instance exists.

{% endif %}{% endif %}
{% if membersPageUrl != "" %}
- [List of all members, including inherited members]({{ membersPageUrl }})

{% endif %}
{% if hasQmlType and qmlType.hasObsoleteMembers %}
- [Obsolete members]({{ qmlType.obsoleteMembersUrl }})

{% endif %}
{% if length(content.blocks) > 0 %}
## Detailed Description
{% endif %}
{% include "partials/md/content_blocks.md" %}

{% if length(sections) > 0 %}
{% for section in sections %}

## {{ section.title }}

| Member | Description |
| --- | --- |
{% for member in section.members %}
| `{{ escape_md_table(member.signature) }}` | {{ escape_md_table(default(member.brief, "")) }} |
{% endfor %}
{% if existsIn(section, "reimplementedMembers") %}

### Reimplemented {{ section.plural }}

| Member | Description |
| --- | --- |
{% for member in section.reimplementedMembers %}
| `{{ escape_md_table(member.signature) }}` | {{ escape_md_table(default(member.brief, "")) }} |
{% endfor %}
{% endif %}
{% if existsIn(section, "inheritedMembers") %}
{% for inherited in section.inheritedMembers %}
- {{ inherited.count }} {{ section.plural }} inherited from {% if inherited.href != "" %}[{{ inherited.className }}]({{ inherited.href }}){% else %}{{ inherited.className }}{% endif %}
{% endfor %}
{% endif %}
{% endfor %}
{% endif %}

{% if length(detailSections) > 0 %}
{% for section in detailSections %}
{% if length(section.members) > 0 %}
## {{ section.title }}

{% for member in section.members %}
{% include "partials/md/member_detail.md" %}
{% endfor %}
{% endif %}
{% endfor %}
{% endif %}
{% include "partials/md/footer.md" %}
