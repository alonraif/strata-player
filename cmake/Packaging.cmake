# Install rules + CPack configuration for Strata Player.
# Included (OPTIONAL) at the end of the root CMakeLists.txt, after all targets exist.
#
# Options / cache variables:
#   LP_BUNDLE_FFMPEG_DIR  prefix of a custom FFmpeg build whose lib/*.so* are bundled into
#                         <prefix>/lib (Linux only; used for the Rocky 9 RPM). Default: none
#   LP_DEB_DEPENDS_EXTRA  extra comma-separated Depends for the DEB
#   LP_PACKAGE_VENDOR     vendor string
#
# Linux layout (DEB/RPM):  /opt/strata-player/{bin,lib,share}
#                          /usr/bin/strata-player, /usr/bin/strata-cli  (symlinks)
#                          /usr/share/applications/strata-player.desktop
#                          /usr/share/icons/hicolor/512x512/apps/strata-player.png
# macOS: install() places the .app in the prefix root; packaging/macos/build-dmg.sh does the real bundling.
# Windows: flat install dir (strata-player.exe + strata-cli.exe); windeployqt/DLL copy done by packaging/windows/build.ps1.

set(LP_PACKAGE_VENDOR "LiveU" CACHE STRING "Package vendor")
set(LP_BUNDLE_FFMPEG_DIR "" CACHE PATH "Custom FFmpeg prefix whose shared libs are bundled (Linux)")
set(LP_DEB_DEPENDS_EXTRA "" CACHE STRING "Extra DEB Depends (comma separated)")

set(_pk_dir ${CMAKE_CURRENT_LIST_DIR}/../packaging)
get_filename_component(_pk_dir "${_pk_dir}" ABSOLUTE)

# ---------------------------------------------------------------- targets
set(_lp_runtime_targets "")
foreach(_t strata-player strata-cli)
  if(TARGET ${_t})
    list(APPEND _lp_runtime_targets ${_t})
  endif()
endforeach()

if(APPLE AND TARGET strata-player)
  set_target_properties(strata-player PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${_pk_dir}/macos/Info.plist.in)
endif()

if(UNIX AND NOT APPLE)
  set(LP_LINUX_PREFIX "/opt/strata-player")
  foreach(_t ${_lp_runtime_targets})
    set_target_properties(${_t} PROPERTIES INSTALL_RPATH "\$ORIGIN/../lib" BUILD_WITH_INSTALL_RPATH OFF)
  endforeach()
  install(TARGETS ${_lp_runtime_targets} RUNTIME DESTINATION bin)
  install(FILES ${CMAKE_CURRENT_LIST_DIR}/../LICENSE-THIRD-PARTY.md DESTINATION share/doc/strata-player)

  # Desktop integration + /usr/bin entry points (absolute paths, DESTDIR-aware)
  if(TARGET strata-player)
    install(FILES ${_pk_dir}/linux/strata-player.desktop DESTINATION /usr/share/applications)
    foreach(_sz 16 32 48 64 128 256 512)
      install(FILES ${_pk_dir}/icons/hicolor/${_sz}x${_sz}/apps/strata-player.png
              DESTINATION /usr/share/icons/hicolor/${_sz}x${_sz}/apps)
    endforeach()
  endif()
  foreach(_t ${_lp_runtime_targets})
    install(CODE "
      file(MAKE_DIRECTORY \"\$ENV{DESTDIR}/usr/bin\")
      execute_process(COMMAND \${CMAKE_COMMAND} -E create_symlink
        \"${LP_LINUX_PREFIX}/bin/${_t}\" \"\$ENV{DESTDIR}/usr/bin/${_t}\")
    ")
  endforeach()

  # Bundled FFmpeg shared libraries (symlinks preserved).
  if(LP_BUNDLE_FFMPEG_DIR)
    # Only the libraries the app links (avfilter for bwdif/yadif; not avdevice). The source-built FFmpeg has no libass.
    # Symlinks are preserved; permissions made executable so rpm/ldconfig treat them as normal shared objects.
    install(DIRECTORY ${LP_BUNDLE_FFMPEG_DIR}/lib/
            DESTINATION lib
            FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
            FILES_MATCHING
              PATTERN "libavcodec.so*" PATTERN "libavformat.so*" PATTERN "libavutil.so*"
              PATTERN "libswscale.so*" PATTERN "libswresample.so*" PATTERN "libavfilter.so*" PATTERN "libpostproc.so*"
              PATTERN "librist.so*" PATTERN "libebur128.so*"
              PATTERN "pkgconfig" EXCLUDE)
  endif()
elseif(APPLE)
  if(TARGET strata-player)
    install(TARGETS strata-player BUNDLE DESTINATION .)
  endif()
  if(TARGET strata-cli)
    install(TARGETS strata-cli RUNTIME DESTINATION bin)
  endif()
else() # Windows
  install(TARGETS ${_lp_runtime_targets} RUNTIME DESTINATION .)
  install(FILES ${CMAKE_CURRENT_LIST_DIR}/../LICENSE-THIRD-PARTY.md DESTINATION .)
endif()

# ---------------------------------------------------------------- CPack common
set(CPACK_PACKAGE_NAME "strata-player")
set(CPACK_PACKAGE_VENDOR "${LP_PACKAGE_VENDOR}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Strata Player - video player and stream analyzer")
set(CPACK_PACKAGE_DESCRIPTION "Video player and analyzer for live (SRT, RIST, UDP, RTP, NDI) and file based media, with SCTE-35, caption, timecode, MPEG-TS, scope and audio loudness analysis.")
set(CPACK_PACKAGE_CONTACT "support@liveu.tv")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_LIST_DIR}/../LICENSE-THIRD-PARTY.md")
set(CPACK_STRIP_FILES ON)
set(CPACK_PACKAGE_CHECKSUM SHA256)

if(UNIX AND NOT APPLE)
  set(CPACK_SET_DESTDIR ON)   # required: files outside the prefix (/usr/bin, /usr/share) use absolute destinations
  # With CPACK_SET_DESTDIR cpack installs using CMAKE_INSTALL_PREFIX, so make that the package prefix too.
  set(CMAKE_INSTALL_PREFIX "${LP_LINUX_PREFIX}")
  set(CPACK_PACKAGING_INSTALL_PREFIX "${LP_LINUX_PREFIX}")
  set(CPACK_PACKAGE_HOMEPAGE_URL "https://www.liveu.tv")

  # Native architecture naming
  execute_process(COMMAND uname -m OUTPUT_VARIABLE _lp_march OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(_lp_march STREQUAL "x86_64")
    set(_deb_arch amd64)
  elseif(_lp_march MATCHES "^(aarch64|arm64)$")
    set(_deb_arch arm64)
    set(_lp_march aarch64)
  else()
    set(_deb_arch ${_lp_march})
  endif()

  # ---- DEB (Ubuntu 24.04 / 26.04): distro Qt6 + distro FFmpeg (has SRT + RIST)
  # The library package names change between releases (24.04: FFmpeg 6.1, libavcodec60; 26.04: FFmpeg 8.0, libavcodec62),
  # so a .deb only installs on the release it was built on. The release goes into the file name.
  set(_deb_distro "")
  if(EXISTS /etc/os-release)
    file(STRINGS /etc/os-release _os_id REGEX "^ID=")
    file(STRINGS /etc/os-release _os_ver REGEX "^VERSION_ID=")
    string(REGEX REPLACE "^ID=\"?([^\"]*)\"?$" "\\1" _os_id "${_os_id}")
    string(REGEX REPLACE "^VERSION_ID=\"?([^\"]*)\"?$" "\\1" _os_ver "${_os_ver}")
    if(_os_id AND _os_ver)
      set(_deb_distro "_${_os_id}${_os_ver}")
    endif()
  endif()
  set(CPACK_DEBIAN_FILE_NAME "strata-player_${PROJECT_VERSION}${_deb_distro}_${_deb_arch}.deb")
  set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "${_deb_arch}")
  set(CPACK_DEBIAN_PACKAGE_SECTION "video")
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)            # needs dpkg-dev in the builder
  # Shared library dependencies (Qt, FFmpeg, libebur128) come from dpkg-shlibdeps with the builder's package names;
  # only packages that are loaded at run time without being linked are listed here.
  # xauth: needed on the server for `ssh -X` (X11 forwarding); libxcb-cursor0: Qt's xcb platform plugin loads it at run time.
  set(_deb_deps "qt6-qpa-plugins, xauth, libxcb-cursor0")
  if(LP_DEB_DEPENDS_EXTRA)
    string(APPEND _deb_deps ", ${LP_DEB_DEPENDS_EXTRA}")
  endif()
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "${_deb_deps}")
  # NDI (optional): libndi from the NDI SDK; on Linux it discovers sources through a running avahi-daemon
  set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "avahi-daemon, libavahi-client3")
  set(CPACK_DEBIAN_COMPRESSION_TYPE xz)
  # Renamed from liveu-player: installing this package replaces the old one.
  set(CPACK_DEBIAN_PACKAGE_REPLACES "liveu-player")
  set(CPACK_DEBIAN_PACKAGE_CONFLICTS "liveu-player")
  set(CPACK_DEBIAN_PACKAGE_PROVIDES "liveu-player")

  # ---- RPM (Rocky 9): distro Qt6, bundled FFmpeg (+ librist) in /opt/strata-player/lib
  set(CPACK_RPM_FILE_NAME "strata-player-${PROJECT_VERSION}.${_lp_march}.rpm")
  set(CPACK_RPM_PACKAGE_ARCHITECTURE "${_lp_march}")
  set(CPACK_RPM_PACKAGE_LICENSE "GPLv3")
  set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")
  set(CPACK_RPM_PACKAGE_URL "https://www.liveu.tv")
  set(CPACK_RPM_PACKAGE_AUTOREQ ON)
  # Renamed from liveu-player: dnf upgrades the old package to this one.
  set(CPACK_RPM_PACKAGE_OBSOLETES "liveu-player")
  set(CPACK_RPM_PACKAGE_PROVIDES "liveu-player = ${PROJECT_VERSION}")
  # xorg-x11-xauth / xcb-util-cursor: `ssh -X` forwarding and Qt's xcb plugin (dlopened, so not auto-detected).
  # The xcb plugin's own libs (libxkbcommon-x11, xcb-util-wm/image/keysyms/renderutil) are linked by the plugin and
  # arrive through qt6-qtbase-gui's dependencies; if the Rocky SSH test shows one missing, add it here.
  set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtbase, qt6-qtbase-gui, qt6-qtmultimedia, qt6-qtsvg, xorg-x11-xauth, xcb-util-cursor")
  # NDI (optional): libndi needs avahi-libs and a running avahi-daemon for discovery
  set(CPACK_RPM_PACKAGE_SUGGESTS "avahi")
  # Do not require/provide the bundled libraries (they are private to /opt/strata-player/lib)
  set(CPACK_RPM_SPEC_MORE_DEFINE "%global __requires_exclude ^(libav(codec|format|util|filter|device)|libsw(scale|resample)|libpostproc|librist|libebur128)[.]so.*\n%global __provides_exclude_from ^/opt/strata-player/lib/.*\n%global _build_id_links none\n%global debug_package %{nil}\n%global __strip /bin/true\n%global __brp_check_rpaths %{nil}")
  set(CPACK_RPM_PACKAGE_DEBUG OFF)
  set(CPACK_RPM_DEBUGINFO_PACKAGE OFF)
  # Directories owned by the base system must not be claimed by this package
  set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
      /usr/bin /usr/share /usr/share/applications /usr/share/icons
      /usr/share/icons/hicolor /usr/share/icons/hicolor/512x512 /usr/share/icons/hicolor/512x512/apps
      /opt)
  set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE "${_pk_dir}/linux/rpm-post.sh")

  set(CPACK_GENERATOR "TGZ")   # overridden on the cpack command line: cpack -G DEB / -G RPM
elseif(WIN32)
  set(CPACK_GENERATOR "ZIP")
elseif(APPLE)
  set(CPACK_GENERATOR "TGZ")
endif()

include(CPack)
