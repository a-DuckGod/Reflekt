# Reflekt Studio: scene editor (Qt 6 Quick). Backend logic lives in a static
# library so it can be unit-tested without the UI.
qt_standard_project_setup(REQUIRES 6.8)
set(CMAKE_AUTOMOC ON)
# Qt headers trip /W4 (C4702 in qvariant.h etc.).
add_compile_options(/external:anglebrackets /external:W0 /wd4702)  # C4702 comes from codegen; external:W0 cannot hide it

add_library(studio_backend STATIC
  src/Core.cpp src/Core.h
  src/SceneDoc.cpp src/SceneDoc.h
  src/QuickGen.cpp src/QuickGen.h
  src/Estimate.cpp src/Estimate.h
  src/JsonDiff.cpp src/JsonDiff.h
  src/SceneTest.cpp src/SceneTest.h
  src/SelfCheck.cpp src/SelfCheck.h
  src/Studio.cpp src/Studio.h
  src/Mica.cpp src/Mica.h
  src/CrashHandler.cpp src/CrashHandler.h
  src/InputMode.cpp src/InputMode.h
  src/UpdateCheck.cpp src/UpdateCheck.h
  src/Updater.cpp src/Updater.h
  src/AiSpec.cpp src/AiSpec.h
  src/AiAssistant.cpp src/AiAssistant.h
  ${CMAKE_SOURCE_DIR}/cli/synth.cpp
)
target_include_directories(studio_backend PUBLIC src ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/cli ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(studio_backend PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Concurrent reflekt_core dwmapi dbghelp winhttp bcrypt)
target_compile_definitions(studio_backend PUBLIC REFLEKT_SOURCE_LIBRARY="${CMAKE_SOURCE_DIR}/library")

qt_add_executable(ReflektStudio WIN32 src/main.cpp)
set_target_properties(ReflektStudio PROPERTIES OUTPUT_NAME "ReflektStudio")
# App icon (design/logo/make_logos.py). Qt gives every window the IDI_ICON1 resource, so
# this one icon covers Explorer, the Start menu shortcut, the taskbar and Alt+Tab.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ReflektStudio.rc"
     CONTENT "IDI_ICON1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/assets/reflekt.ico\"\n")
target_sources(ReflektStudio PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/ReflektStudio.rc")
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/ReflektStudio.rc"
     PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/reflekt.ico")
target_link_libraries(ReflektStudio PRIVATE studio_backend reflekt_uiplugin reflekt_styleplugin Qt6::Quick Qt6::QuickControls2 dwmapi dbghelp)

set(QML_FILES
  qml/Main.qml
  qml/Sidebar.qml
  qml/SceneTabs.qml
  qml/TitleBar.qml
  qml/AppLogo.qml
  qml/CommandPalette.qml
  qml/QuickPage.qml
  qml/QuickOptions.qml
  qml/HomePage.qml
  qml/AssistantBox.qml
  qml/WelcomeOverlay.qml
  qml/GraphPage.qml
  qml/NodeItem.qml
  qml/NodePalette.qml
  qml/MiniMap.qml
  qml/Inspector.qml
  qml/OptionField.qml
  qml/SceneTestPage.qml
  qml/LibraryPage.qml
  qml/DiffPage.qml
  qml/SettingsPage.qml
  qml/SelfTestPage.qml
  qml/StatusBar.qml
)
qt_add_qml_module(ReflektStudio
  URI Reflekt.Studio
  VERSION 1.0
  QML_FILES ${QML_FILES}
  RESOURCES assets/logo.svg
  )

qt_add_translations(ReflektStudio
  TS_FILES i18n/reflekt_studio_tr.ts
  SOURCE_TARGETS ReflektStudio studio_backend reflekt_ui reflekt_style
  LUPDATE_OPTIONS -no-obsolete)

# Ship next to reflekt_core.dll; deploy the Qt runtime there after each build.
add_dependencies(ReflektStudio reflekt_core)
get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
get_filename_component(_qtbin "${_qmake}" DIRECTORY)
add_custom_command(TARGET ReflektStudio POST_BUILD
  COMMAND "${_qtbin}/windeployqt.exe" --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml" --no-translations --no-compiler-runtime
          --no-system-d3d-compiler --no-opengl-sw --skip-plugin-types qmltooling,generic,networkinformation,tls,iconengines
          "$<TARGET_FILE:ReflektStudio>" > "${CMAKE_BINARY_DIR}/windeployqt.log"
  COMMENT "Deploying the Qt runtime next to ReflektStudio.exe")
set_property(TARGET ReflektStudio PROPERTY JOB_POOL_LINK qt_deploy)  # the deploy runs in the link step

if(REFLEKT_BUILD_TESTS)
  add_executable(studio-tests tests/studio_tests.cpp)
  target_link_libraries(studio-tests PRIVATE studio_backend Qt6::Test Qt6::Network bcrypt)
  add_test(NAME studio-tests COMMAND studio-tests)
  set_tests_properties(studio-tests PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qtbin}")
endif()
