{#-
Copyright (C) 2026 The Qt Company Ltd.
SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
-#}
{% for block in note %}
    {% set inlines = block.inlines %}
    {% include "partials/md/inline_content.md" %}
{% endfor %}
