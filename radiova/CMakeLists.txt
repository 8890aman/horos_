cmake_minimum_required(VERSION 3.24)

project(Radiova VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Sql OpenGL OpenGLWidgets Concurrent PrintSupport Network)
# Ubuntu's VTK package is built with MPI; Windows/MinGW VTK builds used for the
# NSIS installer are configured with VTK_USE_MPI=OFF.
if(UNIX AND NOT APPLE)
    find_package(MPI REQUIRED COMPONENTS C)
endif()
find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel RenderingCore RenderingOpenGL2 RenderingAnnotation RenderingVolume RenderingVolumeOpenGL2 InteractionStyle InteractionWidgets FiltersCore FiltersModeling IOGeometry GUISupportQt)

set(GDCM_SKIP_USE_VTK ON)
find_package(GDCM REQUIRED)
include(${GDCM_USE_FILE})
find_package(DCMTK REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
include_directories(${DCMTK_INCLUDE_DIRS})

set(RADIOVA_SOURCES
    src/core/DatabaseStore.cpp
    src/core/DicomNetworkClient.cpp
    src/core/DicomScanner.cpp
    src/core/DicomImageReader.cpp
    src/core/PatientVolume.cpp
    src/core/PhaseGroups.cpp
    src/core/PluginHost.cpp
    src/core/CalciumScore.cpp
    src/core/FileConverter.cpp
    src/core/DicomDocument.cpp
    src/core/DicomTagEditor.cpp
    src/core/DicomText.cpp
    src/core/Anonymizer.cpp
    src/core/BatchExporter.cpp
    src/core/DicomPrintJob.cpp
    src/core/EmailSender.cpp
    src/core/MediaBurner.cpp
    src/core/RoiStore.cpp
    src/net/ActivityCenter.cpp
    src/net/ActivityCenter.h
    src/net/AutoQuery.cpp
    src/net/DicomListener.cpp
    src/net/DicomQueryServer.cpp
    src/net/DicomQueryServer.h
    src/net/DicomRetrieve.cpp
    src/net/DicomSender.cpp
    src/net/PacsNodes.cpp
    src/net/RoutingRules.cpp
    src/net/SelfSignedCertificate.cpp
    src/net/TransferLog.cpp
    src/net/WebServer.cpp
    src/ui/MainWindow.cpp
    src/ui/PrintDialog.cpp
    src/ui/PrintDialog.h
    src/ui/ViewerWindow.cpp
    src/ui/ImageViewport.cpp
    src/ui/HorosExtras.cpp
    src/ui/Horos3DChrome.cpp
    src/ui/ScreenCapture.cpp
    src/ui/ViewerOverlay.cpp
    src/ui/MprWindow.cpp
    src/ui/Viewport3DTools.cpp
    src/ui/VolumeRenderWindow.cpp
    src/ui/SurfaceRenderWindow.cpp
    src/ui/EndoscopyWindow.cpp
    src/ui/QueryRetrieveDialog.cpp
    src/ui/MetadataEditDialog.cpp
    src/ui/DicomMetadataDialog.cpp
    src/ui/AnonymizeDialog.cpp
    src/ui/ExportDialog.cpp
    src/ui/ReportDialog.cpp
    src/ui/DocumentWindow.cpp
    src/ui/PluginRunner.cpp
    src/ui/TransferLogDialog.cpp
    src/ui/PreferencesDialog.cpp
)

# JavaScript engine for plug-ins (quickjs-ng 0.19.0, MIT).
add_library(quickjs STATIC third_party/quickjs/quickjs-amalgam.c)
target_include_directories(quickjs SYSTEM PUBLIC third_party/quickjs)
set_target_properties(quickjs PROPERTIES C_STANDARD 11 C_EXTENSIONS ON POSITION_INDEPENDENT_CODE ON)
target_compile_options(quickjs PRIVATE -w)
target_compile_definitions(quickjs PRIVATE _GNU_SOURCE)
if(NOT CMAKE_BUILD_TYPE)
    target_compile_options(quickjs PRIVATE -O2)
endif()
if(UNIX)
    target_link_libraries(quickjs PUBLIC m pthread)
endif()

# Compiled once and shared by the program and its tests.
add_library(radiova_objects OBJECT ${RADIOVA_SOURCES})
target_include_directories(radiova_objects PUBLIC src ${GDCM_INCLUDE_DIRS})
target_link_libraries(radiova_objects PUBLIC
    quickjs
    OpenSSL::SSL
    OpenSSL::Crypto
    ZLIB::ZLIB
    Qt6::Widgets
    Qt6::Sql
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    Qt6::Concurrent
    Qt6::PrintSupport
    Qt6::Network
    VTK::CommonCore
    VTK::CommonDataModel
    VTK::RenderingCore
    VTK::RenderingOpenGL2
    VTK::RenderingAnnotation
    VTK::RenderingVolume
    VTK::RenderingVolumeOpenGL2
    VTK::InteractionStyle
    VTK::InteractionWidgets
    VTK::FiltersCore
    VTK::FiltersModeling
    VTK::IOGeometry
    VTK::GUISupportQt
    gdcmMSFF
    gdcmMEXD
    gdcmDSED
    gdcmIOD
    gdcmDICT
    gdcmCommon
    ${DCMTK_LIBRARIES}
)

add_executable(radiova src/main.cpp resources/radiova.qrc)
target_link_libraries(radiova PRIVATE radiova_objects)

# Qt loads QPSQL from sqldrivers beside the binary. The system package is not
# installed here, so copy the user-local driver when it is present.
set(RADIOVA_PSQL_PLUGIN "$ENV{HOME}/.local/radiova-postgres/usr/lib/x86_64-linux-gnu/qt6/plugins/sqldrivers/libqsqlpsql.so")
if(EXISTS "${RADIOVA_PSQL_PLUGIN}")
    add_custom_command(TARGET radiova POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:radiova>/sqldrivers"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${RADIOVA_PSQL_PLUGIN}" "$<TARGET_FILE_DIR:radiova>/sqldrivers/libqsqlpsql.so")
endif()

if(WIN32)
    set_target_properties(radiova PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(APPLE)
    set_target_properties(radiova PROPERTIES MACOSX_BUNDLE TRUE)
endif()

add_executable(radiova-smoke-test tests/SmokeTest.cpp)
target_link_libraries(radiova-smoke-test PRIVATE radiova_objects)

add_executable(radiova-screenshot-test tests/ScreenshotTest.cpp resources/radiova.qrc)
target_link_libraries(radiova-screenshot-test PRIVATE radiova_objects)

# Run with: ctest --test-dir build --output-on-failure
find_package(Qt6 QUIET OPTIONAL_COMPONENTS Test)
option(RADIOVA_TESTS "Build the tests" ON)
if(TARGET Qt6::Test AND RADIOVA_TESTS)
    enable_testing()
    # Needs an Orthanc PACS: verify/pacs/run.sh
    add_executable(pacs-check EXCLUDE_FROM_ALL verify/pacs/check.cpp)
    target_link_libraries(pacs-check PRIVATE radiova_objects)
    foreach(name ImagingTests CalciumTests ConversionTests StoreTests NetworkTests PluginTests DocumentTests)
        add_executable(${name} tests/${name}.cpp)
        target_link_libraries(${name} PRIVATE radiova_objects Qt6::Test)
        target_compile_definitions(${name} PRIVATE SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_PLUGIN_PATH=$ENV{HOME}/.local/radiova-postgres/usr/lib/x86_64-linux-gnu/qt6/plugins" TIMEOUT 300)
    endforeach()
endif()

vtk_module_autoinit(
    TARGETS radiova_objects
    MODULES VTK::RenderingOpenGL2 VTK::RenderingAnnotation VTK::RenderingVolumeOpenGL2 VTK::GUISupportQt
)

# ---------------------------------------------------------------------------
# Windows packaging (see packaging/windows)
# Stage with:  cmake --install build --config Release --prefix <staging>
# RADIOVA_DEPLOY_DIRS: semicolon-separated dirs searched for runtime DLLs
# (VTK bin, GDCM bin, MSVC redist, MinGW bin, Qt bin — set per toolchain).
# ---------------------------------------------------------------------------
if(WIN32)
    set(RADIOVA_DEPLOY_DIRS "" CACHE STRING
        "Dirs searched for runtime DLLs when staging the installer")

    install(TARGETS radiova
        RUNTIME_DEPENDENCY_SET radiova_runtime_deps
        RUNTIME DESTINATION .
    )

    install(RUNTIME_DEPENDENCY_SET radiova_runtime_deps
        DESTINATION .
        PRE_EXCLUDE_REGEXES
            "api-ms-.*"
            "ext-ms-.*"
            "hvsi.*"
            "wpax.*"
        POST_EXCLUDE_REGEXES
            ".*[Ss][Yy][Ss][Tt][Ee][Mm]32.*\\.dll$"
            ".*[Ss]ys[Ww][Oo][Ww]64.*\\.dll$"
            ".*[Ww]in[Sx][Ss].*\\.dll$"
        DIRECTORIES ${RADIOVA_DEPLOY_DIRS}
    )
endif()
