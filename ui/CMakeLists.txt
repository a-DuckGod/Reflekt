# Reflekt.Ui: the visual building blocks shared by Reflekt Studio and Reflekt
# Transcode (design tokens, buttons, chips, cards, headers, sliders).
qt_standard_project_setup(REQUIRES 6.8)
set(CMAKE_AUTOMOC ON)
add_compile_options(/external:anglebrackets /external:W0 /wd4702)  # as in studio/: Qt headers trip /W4
qt_add_library(reflekt_ui STATIC)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(reflekt_ui
  URI Reflekt.Ui
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Reflekt/Ui  # must end in the URI's path, or qmllint warns
  VERSION 1.0
  QML_FILES
    qml/Theme.qml
    qml/PillButton.qml
    qml/Chip.qml
    qml/Card.qml
    qml/Field.qml
    qml/Icon.qml
    qml/GlassPanel.qml
    qml/Backdrop.qml
    qml/SectionHeader.qml
    qml/LabeledSlider.qml
    qml/FocusOverlay.qml
    qml/BoundComboBox.qml
    qml/UpdatesSection.qml
    qml/UpdateButton.qml
    qml/CaptionButtons.qml
    qml/ResizeGrips.qml
    qml/ToggleSwitch.qml
    qml/SegmentedControl.qml
    qml/PopupSurface.qml)

# ReflektStyle: Reflekt's look for the stock controls (menus, dropdowns, tooltips, dialogs,
# number boxes, scroll bars), so every one of them is rounded and themed without call-site
# changes. Everything else falls back to the Basic style. Set with QQuickStyle::setStyle("ReflektStyle").
qt_add_library(reflekt_style STATIC)
qt_add_qml_module(reflekt_style
  URI ReflektStyle
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/ReflektStyle
  VERSION 1.0
  IMPORTS QtQuick.Controls.Basic
  QML_FILES
    style/Menu.qml
    style/MenuItem.qml
    style/MenuSeparator.qml
    style/ToolTip.qml
    style/ComboBox.qml
    style/SpinBox.qml
    style/Dialog.qml
    style/DialogButtonBox.qml
    style/ScrollBar.qml)
