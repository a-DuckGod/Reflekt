# Reflekt.Ui: the visual building blocks shared by Reflekt Studio and Reflekt
# Transcode (design tokens, buttons, chips, cards, headers, sliders).
qt_standard_project_setup(REQUIRES 6.8)
set(CMAKE_AUTOMOC ON)
add_compile_options(/external:anglebrackets /external:W0 /wd4702)  # as in studio/: Qt headers trip /W4
qt_add_library(reflekt_ui STATIC)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(reflekt_ui
  URI Reflekt.Ui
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
    qml/UpdateBanner.qml
    qml/ToggleSwitch.qml
    qml/SegmentedControl.qml)
