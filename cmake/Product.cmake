# Single source of truth for product naming. Everything user-visible
# (plug-in format name, window titles, install folders, store folder)
# derives from these variables via configure_file(product_config.h.in).
set(REFLEKT_PRODUCT_NAME        "Reflekt")
set(REFLEKT_EDITOR_NAME         "Reflekt Studio")
set(REFLEKT_TRANSCODER_NAME     "Reflekt Transcode")
set(REFLEKT_VENDOR              "Reflekt")
set(REFLEKT_STORE_DIR_NAME      "Reflekt")      # %LOCALAPPDATA%\<this>
set(REFLEKT_FILE_EXT_SCENE      ".reflekt-scene")
set(REFLEKT_INSTALL_DIR_NAME    "Reflekt")      # %ProgramFiles%\<this>\bin holds core + FFmpeg
set(REFLEKT_REGISTRY_KEY        "SOFTWARE\\\\Reflekt")  # HKLM, value InstallDir
set(REFLEKT_VERSION             "0.1.0")
# Premiere exporter four-char codes; must stay stable once released or
# users' saved .epr presets stop resolving.
set(REFLEKT_PR_FILETYPE_FOURCC  "RFLK")
set(REFLEKT_PR_CLASSID_FOURCC   "RFLX")
