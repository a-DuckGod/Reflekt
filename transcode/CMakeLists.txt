# Reflekt Transcode: batch / watch-folder transcoding with the same scenes and
# engine as the Premiere exporter. Shares Studio's backend (core access) and
# the Reflekt.Ui QML module.
qt_standard_project_setup(REQUIRES 6.8)
set(CMAKE_AUTOMOC ON)
add_compile_options(/external:anglebrackets /external:W0 /wd4702)  # as in studio/: Qt headers trip /W4
get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
get_filename_component(_qtbin "${_qmake}" DIRECTORY)

add_library(transcode_backend STATIC
  src/Naming.cpp src/Naming.h
  src/JobModel.cpp src/JobModel.h
  src/WatchFolders.cpp src/WatchFolders.h
  src/App.cpp src/App.h)
target_include_directories(transcode_backend PUBLIC src)
target_link_libraries(transcode_backend PUBLIC studio_backend Qt6::Gui Qt6::Concurrent)

qt_add_executable(ReflektTranscode WIN32 src/main.cpp)
set_target_properties(ReflektTranscode PROPERTIES OUTPUT_NAME "ReflektTranscode")
# App icon (design/logo/make_transcode_logos.py): Explorer, the Start menu, the taskbar and Alt+Tab.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ReflektTranscode.rc"
     CONTENT "IDI_ICON1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/assets/transcode.ico\"\n")
target_sources(ReflektTranscode PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/ReflektTranscode.rc")
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/ReflektTranscode.rc"
     PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/transcode.ico")
target_link_libraries(ReflektTranscode PRIVATE transcode_backend reflekt_uiplugin reflekt_styleplugin Qt6::Quick Qt6::QuickControls2)

qt_add_qml_module(ReflektTranscode
  URI Reflekt.Transcode
  VERSION 1.0
  QML_FILES
    qml/Main.qml
    qml/QueuePage.qml
    qml/JobRow.qml
    qml/WatchPage.qml
    qml/SettingsPage.qml
  RESOURCES assets/logo.svg)

qt_add_translations(ReflektTranscode
  TS_FILES i18n/reflekt_transcode_tr.ts
  SOURCE_TARGETS ReflektTranscode transcode_backend studio_backend reflekt_ui reflekt_style
  LUPDATE_OPTIONS -no-obsolete)

add_dependencies(ReflektTranscode reflekt_core)
add_custom_command(TARGET ReflektTranscode POST_BUILD
  COMMAND "${_qtbin}/windeployqt.exe" --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml" --no-translations --no-compiler-runtime
          --no-system-d3d-compiler --no-opengl-sw --skip-plugin-types qmltooling,generic,networkinformation,tls,iconengines
          "$<TARGET_FILE:ReflektTranscode>" > "${CMAKE_BINARY_DIR}/windeployqt-transcode.log"
  COMMENT "Deploying the Qt runtime next to ReflektTranscode.exe")
set_property(TARGET ReflektTranscode PROPERTY JOB_POOL_LINK qt_deploy)  # the deploy runs in the link step

if(REFLEKT_BUILD_TESTS)
  add_executable(transcode-tests tests/transcode_tests.cpp)
  target_link_libraries(transcode-tests PRIVATE transcode_backend Qt6::Test)
  add_test(NAME transcode-tests COMMAND transcode-tests)
  set_tests_properties(transcode-tests PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qtbin}")
endif()
