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
set(REFLEKT_VERSION             "0.3.1")
# Update feed (see docs/updates.md). Installed copies read the signed manifest from the latest
# GitHub release of this repository (scripts\release\release.ps1 publishes one), with the public key
# in scripts/release/update-public-key.txt (scripts\release\new-signing-key.ps1 writes it).
# Without that file, builds don't check for updates. Per build, e.g. for another host:
#   build.cmd -DREFLEKT_UPDATE_URL=https://updates.example.com/reflekt/latest.json -DREFLEKT_UPDATE_PUBKEY=<base64>
#   build.cmd -DREFLEKT_UPDATE_URL=OFF        (no update checks)
set(REFLEKT_RELEASES_REPO "a-DuckGod/Reflekt")  # GitHub owner/name that publishes the releases
set(REFLEKT_UPDATE_URL    "" CACHE STRING "HTTPS URL of the signed update manifest (latest.json); empty: this repository's latest GitHub release; OFF: no update checks")
set(REFLEKT_UPDATE_PUBKEY "" CACHE STRING "Base64 ECDSA P-256 public key (raw X||Y) that signs the manifest; empty: scripts/release/update-public-key.txt")
set(REFLEKT_UPDATE_URL_BUILT "${REFLEKT_UPDATE_URL}")
if(REFLEKT_UPDATE_URL_BUILT STREQUAL "")
  set(REFLEKT_UPDATE_URL_BUILT "https://github.com/${REFLEKT_RELEASES_REPO}/releases/latest/download/latest.json")
elseif(REFLEKT_UPDATE_URL_BUILT STREQUAL "OFF")
  set(REFLEKT_UPDATE_URL_BUILT "")
elseif(NOT REFLEKT_UPDATE_URL_BUILT MATCHES "^https://")
  message(FATAL_ERROR "REFLEKT_UPDATE_URL must be an https:// address (or OFF): ${REFLEKT_UPDATE_URL_BUILT}")
endif()
set(REFLEKT_UPDATE_PUBKEY_BUILT "${REFLEKT_UPDATE_PUBKEY}")
set(_rk_pubkey_file "${CMAKE_CURRENT_LIST_DIR}/../scripts/release/update-public-key.txt")
if(REFLEKT_UPDATE_PUBKEY_BUILT STREQUAL "" AND EXISTS "${_rk_pubkey_file}")
  file(READ "${_rk_pubkey_file}" REFLEKT_UPDATE_PUBKEY_BUILT)
  string(STRIP "${REFLEKT_UPDATE_PUBKEY_BUILT}" REFLEKT_UPDATE_PUBKEY_BUILT)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_rk_pubkey_file}")
endif()
if(NOT REFLEKT_UPDATE_PUBKEY_BUILT STREQUAL "" AND NOT REFLEKT_UPDATE_PUBKEY_BUILT MATCHES "^[A-Za-z0-9+/]+=*$")
  message(FATAL_ERROR "The update public key isn't base64: ${REFLEKT_UPDATE_PUBKEY_BUILT}")
endif()
string(LENGTH "${REFLEKT_UPDATE_PUBKEY_BUILT}" _rk_pubkey_len)
if(NOT _rk_pubkey_len EQUAL 0 AND NOT _rk_pubkey_len EQUAL 88)
  message(FATAL_ERROR "The update public key must be 88 base64 characters (a raw 64-byte P-256 key), not ${_rk_pubkey_len}.")
endif()
# Premiere exporter four-char codes; must stay stable once released or
# users' saved .epr presets stop resolving.
set(REFLEKT_PR_FILETYPE_FOURCC  "RFLK")
set(REFLEKT_PR_CLASSID_FOURCC   "RFLX")
