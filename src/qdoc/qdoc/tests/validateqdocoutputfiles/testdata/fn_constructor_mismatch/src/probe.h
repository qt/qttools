// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#ifndef PROBE_H
#define PROBE_H

class ConstructorProbe
{
public:
    explicit ConstructorProbe(long long size, int tag = 0);
};

class ImplicitProbe
{
};

#endif
