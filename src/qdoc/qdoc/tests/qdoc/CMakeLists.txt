# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

if(NOT QT_BUILD_STANDALONE_TESTS AND NOT QT_BUILDING_QT)
    cmake_minimum_required(VERSION 3.16)
    project(tst_QDoc LANGUAGES CXX)
    find_package(Qt6BuildInternals REQUIRED COMPONENTS STANDALONE_TEST)
endif()

if(QT_QDOC_ENABLE_TEMPLATE_GENERATOR)
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../cmake")
    find_package(nlohmann_json REQUIRED)
    find_package(Inja REQUIRED)
endif()

qt_internal_add_test(tst_QDoc
    SOURCES
        main.cpp
        boundaries/filesystem/catch_filepath.cpp
        boundaries/filesystem/catch_directorypath.cpp
        filesystem/catch_fileresolver.cpp
        node/catch_genustypes.cpp
        node/catch_findflags.cpp
        fnlookup/catch_fnlookupresult.cpp
        inclusion/catch_inclusionstrategytests.cpp
        outputproducerregistry/catch_outputproducerregistry.cpp
        ../../src/qdoc/boundaries/filesystem/filepath.cpp
        ../../src/qdoc/boundaries/filesystem/directorypath.cpp
        ../../src/qdoc/boundaries/filesystem/resolvedfile.cpp
        ../../src/qdoc/filesystem/fileresolver.cpp
        ../../src/qdoc/outputproducerregistry.cpp
        ../../src/qdoc/genustypes.h
        parameters/catch_parameter.cpp
        parameters/catch_parameters.cpp
        ../../src/qdoc/parameter.cpp
        ../../src/qdoc/parameters.cpp
        ../../src/qdoc/codechunk.cpp
        ../../src/qdoc/tokenizer.cpp
        location/catch_location.cpp
        location/catch_locationplan.cpp
        ../../src/qdoc/locationplanlookup.cpp
        text/catch_text.cpp
        text/catch_textutils.cpp
        text/qdocdatabase_stub.cpp
        ../../src/qdoc/atom.cpp
        ../../src/qdoc/config.cpp
        ../../src/qdoc/location.cpp
        ../../src/qdoc/qdoccommandlineparser.cpp
        ../../src/qdoc/qdoclogging.cpp
        ../../src/qdoc/outputdirectory.cpp
        ../../src/qdoc/text.cpp
        ../../src/qdoc/textutils.cpp
    INCLUDE_DIRECTORIES
        ../../src/
    LIBRARIES
        Qt::QDocCatchPrivate
        Qt::QDocCatchConversionsPrivate
        Qt::QDocCatchGeneratorsPrivate
)

qt_internal_extend_target(tst_QDoc
    CONDITION QT_QDOC_ENABLE_TEMPLATE_GENERATOR
    SOURCES
        injabridge/catch_injabridge.cpp
        templategenerator/catch_templategenerator.cpp
        ir/catch_document.cpp
        ir/catch_contentblock.cpp
        ir/catch_link.cpp
        ir/catch_listexpander.cpp
        ir/catch_atomcontext.cpp
        ir/catch_builder.cpp
        ir/catch_catalogentry.cpp
        ir/catch_contentbuilder.cpp
        ir/catch_member.cpp
        ir/catch_signaturespan.cpp
        ir/catch_sorting.cpp
        ../../src/qdoc/injabridge.cpp
        ../../src/qdoc/ir/member.cpp
        ../../src/qdoc/ir/builder.cpp
        ../../src/qdoc/ir/catalogentry.cpp
        ../../src/qdoc/ir/contentbuilder.cpp
        ../../src/qdoc/ir/contentblock.cpp
        ../../src/qdoc/ir/document.cpp
        ../../src/qdoc/ir/link.cpp
        ../../src/qdoc/ir/listexpander.cpp
        ../../src/qdoc/ir/listplaceholder.cpp
        ../../src/qdoc/ir/signaturespan.cpp
        ../../src/qdoc/ir/sorting.cpp
    LIBRARIES
        Inja::inja
        nlohmann_json::nlohmann_json
    DEFINES
        QDOC_TEMPLATE_GENERATOR_ENABLED
        QDOC_TEMPLATE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../src/qdoc/templates"
)

if(TARGET WrapLibClang::WrapLibClang)
    qt_internal_extend_target(tst_QDoc
        SOURCES
            fnlookup/catch_hiddenfriendtypekey.cpp
            ../../src/qdoc/hiddenfriendtypekey.cpp
        LIBRARIES
            WrapLibClang::WrapLibClang
            clangTooling
        DEFINES
            QT_NO_KEYWORDS
            LIBCLANG_VERSION_MAJOR=${QT_LIB_CLANG_VERSION_MAJOR}
    )

    # Like the qdoc tool, link the provisioned static Clang libraries without -fPIE.
    set_target_properties(tst_QDoc PROPERTIES POSITION_INDEPENDENT_CODE FALSE)
endif()
