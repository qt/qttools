{#-
Copyright (C) 2026 The Qt Company Ltd.
SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

Render the inlines array without adding whitespace between inline elements.
-#}
{% for i in inline_events(inlines) %}
    {% if i.closing %}
        {% if i.type == "link" and existsIn(i, "href") %}]({{ i.href }}){%
        else if i.type == "bold" %}**{%
        else if i.type == "italic" or i.type == "parameter" %}_{%
        else if i.type == "code" or i.type == "teletype" %}`{%
        else if i.type == "underline" %}</u>{%
        else if i.type == "strikethrough" %}~~{%
        else if i.type == "subscript" %}</sub>{%
        else if i.type == "superscript" %}</sup>{% endif %}
    {% else %}
        {% if i.type == "line-break" %}<br/>{%
        else if i.type == "image" %}![{{ default(i.title, "") }}]({{ default(i.href, "") }}){%
        else if i.type == "target" %}<a id="{{ i.text }}"></a>{%
        else if i.type != "keyword" %}
            {% if i.type == "link" and existsIn(i, "href") %}[{%
            else if i.type == "bold" %}**{%
            else if i.type == "italic" or i.type == "parameter" %}_{%
            else if i.type == "code" or i.type == "teletype" %}`{%
            else if i.type == "underline" %}<u>{%
            else if i.type == "strikethrough" %}~~{%
            else if i.type == "subscript" %}<sub>{%
            else if i.type == "superscript" %}<sup>{% endif %}
            {{- i.text }}{% endif %}
    {% endif %}
{% endfor %}
