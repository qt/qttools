# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: LicenseRef-Qt-Commercial OR BSD-3-Clause

cmake_minimum_required(VERSION 3.16)
project(textfinder LANGUAGES CXX)

if(NOT DEFINED INSTALL_EXAMPLESDIR)
    set(INSTALL_EXAMPLESDIR "examples")
endif()

set(INSTALL_EXAMPLEDIR "${INSTALL_EXAMPLESDIR}/uitools/textfinder")

#! [0]
find_package(Qt6 REQUIRED COMPONENTS Core Gui UiTools Widgets)

qt_standard_project_setup()
#! [0]

qt_add_executable(textfinder
    main.cpp
    textfinder.cpp textfinder.h
)

set_target_properties(textfinder PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
)

#! [1]
target_link_libraries(textfinder PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::UiTools
    Qt6::Widgets
)
#! [1]

# Resources:
set(textfinder_resource_files
    "forms/input.txt"
    "forms/textfinder.ui"
)

qt_add_resources(textfinder "textfinder"
    PREFIX
        "/"
    FILES
        ${textfinder_resource_files}
)

install(TARGETS textfinder
    RUNTIME DESTINATION "${INSTALL_EXAMPLEDIR}"
    BUNDLE DESTINATION "${INSTALL_EXAMPLEDIR}"
    LIBRARY DESTINATION "${INSTALL_EXAMPLEDIR}"
)
