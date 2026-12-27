cmake_minimum_required(VERSION 3.24)
set(TAILREMOTE_VERSION "2.0.0" CACHE STRING "Release version (e.g. 1.0.2 or v1.0.2)")
string(REGEX REPLACE "^[vV]" "" _tv_ver "${TAILREMOTE_VERSION}")
if(_tv_ver MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)\\.([0-9]+)")
  set(TV_NUMERIC_VERSION "${CMAKE_MATCH_1}")
  set(TV_VERSION_TWEAK "${CMAKE_MATCH_2}")
  set(TV_DISPLAY_VERSION "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
elseif(_tv_ver MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)")
  set(TV_NUMERIC_VERSION "${CMAKE_MATCH_1}")
  set(TV_VERSION_TWEAK "0")
  set(TV_DISPLAY_VERSION "${CMAKE_MATCH_1}")
else()
  set(TV_NUMERIC_VERSION "2.0.0")
  set(TV_VERSION_TWEAK "0")
  set(TV_DISPLAY_VERSION "2.0.0")
endif()
project(TailRemoteWindows VERSION ${TV_NUMERIC_VERSION} LANGUAGES C CXX RC)
function(tv_add_version_rc target desc internal orig)
  set(TV_FILE_DESCRIPTION "${desc}")
  set(TV_INTERNAL_NAME "${internal}")
  set(TV_ORIGINAL_FILENAME "${orig}")
  set(rc_file "${CMAKE_CURRENT_BINARY_DIR}/${target}_version.rc")
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Version.rc.in" "${rc_file}" @ONLY)
  target_sources(${target} PRIVATE "${rc_file}")
endfunction()
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  foreach(_flag_var CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_MINSIZEREL)
    string(REGEX REPLACE "(^| )[/-]EH[ascr-]+" "" ${_flag_var} "${${_flag_var}}")
  endforeach()
  foreach(_flag_var CMAKE_C_FLAGS_RELEASE CMAKE_CXX_FLAGS_RELEASE)
    string(REGEX REPLACE "(^| )[/-]Ob[0-9]" "" ${_flag_var} "${${_flag_var}}")
  endforeach()
  set(_tv_is_mixed_target "$<OR:$<STREQUAL:$<TARGET_PROPERTY:NAME>,media>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,rtc>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,tailrtc>>")
  set(_tv_is_setup_target "$<STREQUAL:$<TARGET_PROPERTY:NAME>,TailRemote.Setup>")
  add_compile_options(
    $<$<CONFIG:Release>:/O1>
    $<$<AND:$<CONFIG:Release>,$<NOT:${_tv_is_mixed_target}>>:/Ob0>
    $<$<CONFIG:Release>:/Gy>
    $<$<CONFIG:Release>:/Gw>
    $<$<AND:$<CONFIG:Release>,$<NOT:${_tv_is_setup_target}>>:/GL>
    $<$<CONFIG:Release>:/Zc:inline>
    $<$<COMPILE_LANGUAGE:CXX>:/GR->
    $<$<COMPILE_LANGUAGE:CXX>:/EHs-c->
  )
  add_compile_definitions(
    $<$<COMPILE_LANGUAGE:CXX>:_USE_STD_VECTOR_ALGORITHMS=0>
    $<$<COMPILE_LANGUAGE:CXX>:_HAS_STATIC_RTTI=0>
    $<$<COMPILE_LANGUAGE:CXX>:_HAS_EXCEPTIONS=0>
  )
  add_link_options(
    $<$<CONFIG:Release>:/OPT:REF>
    $<$<CONFIG:Release>:/OPT:ICF=10>
    $<$<AND:$<CONFIG:Release>,$<NOT:${_tv_is_setup_target}>>:/LTCG>
    $<$<CONFIG:Release>:/INCREMENTAL:NO>
    $<$<CONFIG:Release>:/DEBUG:NONE>
    $<$<CONFIG:Release>:/EMITTOOLVERSIONINFO:NO>
    $<$<CONFIG:Release>:/Brepro>
    $<$<CONFIG:Release>:/NOCOFFGRPINFO>
  )
  set(CMAKE_STATIC_LINKER_FLAGS_RELEASE "${CMAKE_STATIC_LINKER_FLAGS_RELEASE} /LTCG")
endif()

add_library(noeh_stubs OBJECT host/NoEhStubs.cpp)
add_library(media STATIC
  host/media/SehGuard.c
  host/focus/TextFocusProbe.cpp
  host/media/WgcTrayBridge.cpp
  host/media/Desktop.cpp
  host/media/DesktopCapture.cpp
  host/media/DesktopColor.cpp
  host/media/DesktopGdi.cpp
  host/media/Encoder.cpp
  host/media/EncoderFrame.cpp
  host/media/EncoderSelection.cpp
)
target_sources(media INTERFACE $<TARGET_OBJECTS:noeh_stubs>)
target_include_directories(media PUBLIC host host/json)
target_compile_definitions(media PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
if(MSVC)
  target_link_options(media PUBLIC $<$<NOT:$<CONFIG:Debug>>:/NODEFAULTLIB:libucrt.lib>)
endif()
target_link_libraries(media PUBLIC $<$<NOT:$<CONFIG:Debug>>:ucrt.lib> advapi32 uuid uiautomationcore d3d11 d3dcompiler dxgi shcore windowsapp mfplat mfuuid ole32 oleaut32 winmm)

set(TAILRTC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TAILRTC_DTLS_SERVER_ONLY ON CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../tailrtc" "${CMAKE_CURRENT_BINARY_DIR}/tailrtc")

add_library(rtc STATIC
  host/json/Json.cpp
  host/input/Stylus.cpp
  host/rtc/Input.cpp
  host/rtc/RtcMedia.cpp
  host/rtc/Session.cpp
  host/rtc/Loopback.cpp
  ../shared/TailOpus.c
)
target_include_directories(rtc PRIVATE ../shared)
set_target_properties(rtc PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_definitions(rtc PUBLIC _WIN32_WINNT=0x0A00)
target_compile_options(rtc PUBLIC /utf-8)
target_link_libraries(rtc PUBLIC media tailrtc ws2_32 iphlpapi avrt
  ole32 oleaut32 crypt32 bcrypt advapi32 shell32 user32 gdi32 shlwapi uuid mf mfplat mfuuid d3dcompiler dwmapi winmm wtsapi32)

if(MSVC)
  # Keep /Ob1 on hot per-frame / per-packet TUs; compile cold control-plane TUs with /Ob0 for size.
  set(_tv_hot_tus
    DesktopCapture.cpp DesktopColor.cpp Encoder.cpp EncoderFrame.cpp TailOpus.c
    tailrtc_crypto.c tailrtc_send.c
    srtp_wrap.c rtp_rtcp.c bwe.c tailrtc_media.c tailrtc_transport.c sctp_data.c
  )
  foreach(_tgt media rtc tailrtc)
    get_target_property(_src_dir ${_tgt} SOURCE_DIR)
    get_target_property(_srcs ${_tgt} SOURCES)
    foreach(_src IN LISTS _srcs)
      if(_src MATCHES "^\\$<")
        continue()
      endif()
      if(IS_ABSOLUTE "${_src}")
        set(_src_path "${_src}")
      else()
        set(_src_path "${_src_dir}/${_src}")
      endif()
      get_filename_component(_name "${_src_path}" NAME)
      if(_name IN_LIST _tv_hot_tus)
        set_source_files_properties("${_src_path}" TARGET_DIRECTORY ${_tgt} PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:/Ob1>")
      else()
        set_source_files_properties("${_src_path}" TARGET_DIRECTORY ${_tgt} PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:/Ob0>")
      endif()
    endforeach()
  endforeach()
endif()

add_library(host STATIC
  host/DisplayModes.cpp
  host/transfer/DropTargetProbe.cpp
  host/Host.cpp
  host/HostAuth.cpp
  host/HostRoutes.cpp
  host/HostSessionRoutes.cpp
  host/TailHTTP.cpp
  host/Tailnet.cpp
  host/SettingsStore.cpp
  host/HttpClient.cpp
  host/Preferences.cpp
  host/Peer.cpp
  host/Service.cpp
  host/cli/Cli.cpp
  host/cli/CliStatus.cpp
  host/cli/CliService.cpp
  host/transfer/Transfer.cpp
  host/transfer/TransferClipboard.cpp
  host/transfer/TransferClipboardBridge.cpp
  host/DirectNetwork.cpp
  host/mdns/DirectMdns.cpp
  host/Firewall.cpp
  host/WakeOnLAN.cpp
  host/I18n.cpp
  host/updater/Updater.cpp
  host/updater/UpdaterApply.cpp
  host/VirtualDisplay.cpp
  host/VirtualDisplayPackage.cpp
)
target_link_libraries(host PUBLIC rtc winhttp wtsapi32 wintrust version setupapi cfgmgr32 newdev windowscodecs powrprof)

add_executable(TailRemote WIN32
  host/Main.cpp
  Packaging/Icon.rc
  panel/Panel.cpp
  panel/PanelMessages.cpp
  panel/PanelLayout.cpp
  panel/PanelDraw.cpp
  panel/PanelPeer.cpp
  panel/PanelActions.cpp
  panel/PanelRender.cpp
  panel/PanelDialogs.cpp
  panel/PanelPopupMenu.cpp
  panel/PanelUia.cpp
  ../shared/MiniQr.c
  panel/app.manifest
  installer/Installer.cpp
  installer/InstallerCore.cpp
  installer/InstallerPayload.cpp
  installer/InstallerWorker.cpp
  installer/LzmaBcj.c
  installer/TarUnpack.c
)
tv_add_version_rc(TailRemote "TailRemote" "TailRemote" "TailRemote.exe")
target_include_directories(TailRemote PRIVATE host panel installer ../shared)
target_link_libraries(TailRemote PRIVATE host comctl32 d2d1 dwrite uiautomationcore userenv)

add_executable(tailremote-cli host/cli/CliMain.c)
tv_add_version_rc(tailremote-cli "TailRemote CLI" "tailremote" "tailremote.com")
target_compile_definitions(tailremote-cli PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_compile_options(tailremote-cli PRIVATE /GS- /utf-8)
target_link_options(tailremote-cli PRIVATE /NODEFAULTLIB /ENTRY:mainCRTStartup /SUBSYSTEM:CONSOLE)
target_link_libraries(tailremote-cli PRIVATE kernel32)
set_target_properties(tailremote-cli PROPERTIES OUTPUT_NAME "tailremote" SUFFIX ".com")

add_custom_target(sync_web ALL
  COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:TailRemote>/Web"
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/../web" "$<TARGET_FILE_DIR:TailRemote>/Web")

add_executable(TailRemote.Setup WIN32 Packaging/Icon.rc installer/SetupBootstrap.c installer/LzmaBcj.c installer/TarUnpack.c installer/app.manifest)
tv_add_version_rc(TailRemote.Setup "TailRemote Setup" "TailRemote.Setup" "TailRemote-Setup.exe")
target_compile_options(TailRemote.Setup PRIVATE /O1 /GS- /utf-8)
target_compile_definitions(TailRemote.Setup PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_link_options(TailRemote.Setup PRIVATE /NODEFAULTLIB /ENTRY:wWinMainCRTStartup /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF=10 /INCREMENTAL:NO)
target_link_libraries(TailRemote.Setup PRIVATE kernel32 user32)

option(TAILREMOTE_HTTP_TESTS "Build isolated raw TCP HTTP contract fixture" OFF)
if(TAILREMOTE_HTTP_TESTS)
  add_executable(tailremote-http-test ../tests/windows/http-test-host.cpp Packaging/Icon.rc)
  target_link_libraries(tailremote-http-test PRIVATE host)
endif()

option(TAILREMOTE_BUILD_TESTS "Build Windows unit tests" OFF)
if(TAILREMOTE_BUILD_TESTS)
  enable_testing()

  add_executable(test_media_clock ../tests/media/media_clock_contract.c)
  target_include_directories(test_media_clock PRIVATE ../shared)
  set_target_properties(test_media_clock PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_compile_options(test_media_clock PRIVATE /W4 /WX)
  add_test(NAME test_media_clock COMMAND test_media_clock)

  add_executable(test_json tests/test_json.cpp host/json/Json.cpp)
  target_include_directories(test_json PRIVATE host host/json)
  add_test(NAME test_json COMMAND test_json)

  add_executable(test_capture_fit tests/test_capture_fit.cpp)
  target_include_directories(test_capture_fit PRIVATE host)
  add_test(NAME test_capture_fit COMMAND test_capture_fit)

  add_executable(test_software_pipeline tests/test_software_pipeline.cpp)
  target_link_libraries(test_software_pipeline PRIVATE media gdi32 user32)
  add_test(NAME test_software_pipeline COMMAND test_software_pipeline)

  add_executable(test_encoder_async tests/test_encoder_async.cpp)
  target_link_libraries(test_encoder_async PRIVATE media)
  add_test(NAME test_encoder_async COMMAND test_encoder_async)

  add_executable(test_transfer_path tests/test_transfer_path.cpp)
  target_include_directories(test_transfer_path PRIVATE host)
  add_test(NAME test_transfer_path COMMAND test_transfer_path)

  add_executable(test_miniqr tests/test_miniqr.cpp ../shared/MiniQr.c)
  set_target_properties(test_miniqr PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  add_test(NAME test_miniqr COMMAND test_miniqr)

  add_executable(test_tailopus tests/test_tailopus.cpp ../shared/TailOpus.c)
  set_target_properties(test_tailopus PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  add_test(NAME test_tailopus COMMAND test_tailopus)

  add_executable(test_lzma_bcj tests/test_lzma_bcj.cpp installer/LzmaBcj.c)
  set_target_properties(test_lzma_bcj PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
  add_test(NAME test_lzma_bcj COMMAND test_lzma_bcj)
  set(Python3_FIND_STRATEGY LOCATION)
  set(Python3_FIND_REGISTRY NEVER)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_test(NAME test_package_payload COMMAND ${Python3_EXECUTABLE}
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_package_payload.py" $<TARGET_FILE:test_lzma_bcj>)

  add_executable(test_wake_on_lan tests/test_wake_on_lan.cpp)
  target_link_libraries(test_wake_on_lan PRIVATE host)
  add_test(NAME test_wake_on_lan COMMAND test_wake_on_lan)

  add_executable(test_direct_network tests/test_direct_network.cpp)
  target_link_libraries(test_direct_network PRIVATE host)
  add_test(NAME test_direct_network COMMAND test_direct_network)

  add_executable(test_input tests/test_input.cpp host/rtc/Input.cpp host/input/Stylus.cpp $<TARGET_OBJECTS:noeh_stubs>)
  target_include_directories(test_input PRIVATE host)
  target_compile_definitions(test_input PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
  if(MSVC)
    target_link_options(test_input PRIVATE $<$<NOT:$<CONFIG:Debug>>:/NODEFAULTLIB:libucrt.lib>)
  endif()
  target_link_libraries(test_input PRIVATE $<$<NOT:$<CONFIG:Debug>>:ucrt.lib> user32 wtsapi32)
  add_test(NAME test_input COMMAND test_input)

  add_executable(test_stylus tests/test_stylus.cpp host/rtc/Input.cpp host/input/Stylus.cpp $<TARGET_OBJECTS:noeh_stubs>)
  target_include_directories(test_stylus PRIVATE host)
  target_compile_definitions(test_stylus PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
  if(MSVC)
    target_link_options(test_stylus PRIVATE $<$<NOT:$<CONFIG:Debug>>:/NODEFAULTLIB:libucrt.lib>)
  endif()
  target_link_libraries(test_stylus PRIVATE $<$<NOT:$<CONFIG:Debug>>:ucrt.lib> user32 wtsapi32)
  add_test(NAME test_stylus COMMAND test_stylus)

  add_executable(test_wheel tests/test_wheel.cpp host/rtc/Input.cpp host/input/Stylus.cpp $<TARGET_OBJECTS:noeh_stubs>)
  target_include_directories(test_wheel PRIVATE host)
  target_compile_definitions(test_wheel PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00)
  if(MSVC)
    target_link_options(test_wheel PRIVATE $<$<NOT:$<CONFIG:Debug>>:/NODEFAULTLIB:libucrt.lib>)
  endif()
  target_link_libraries(test_wheel PRIVATE $<$<NOT:$<CONFIG:Debug>>:ucrt.lib> user32 wtsapi32)
  add_test(NAME test_wheel COMMAND test_wheel)

  add_executable(test_tailnet_serve tests/test_tailnet_serve.cpp host/json/Json.cpp)
  target_include_directories(test_tailnet_serve PRIVATE host host/json)
  add_test(NAME test_tailnet_serve COMMAND test_tailnet_serve)

  add_executable(test_session_bitrate tests/test_session_bitrate.cpp)
  target_link_libraries(test_session_bitrate PRIVATE host)
  add_test(NAME test_session_bitrate COMMAND test_session_bitrate)

  add_executable(test_transfer_download tests/test_transfer_download.cpp)
  target_link_libraries(test_transfer_download PRIVATE host)
  add_test(NAME test_transfer_download COMMAND test_transfer_download)

  add_executable(test_privileged_boundaries tests/test_privileged_boundaries.cpp)
  target_link_libraries(test_privileged_boundaries PRIVATE host)
  add_test(NAME test_privileged_boundaries COMMAND test_privileged_boundaries)

  add_executable(test_peers_auth tests/test_peers_auth.cpp)
  target_link_libraries(test_peers_auth PRIVATE host)
  add_test(NAME test_peers_auth COMMAND test_peers_auth)

  add_executable(test_peer_discovery tests/test_peer_discovery.cpp host/Peer.cpp)
  target_compile_definitions(test_peer_discovery PRIVATE readTailnet=fixtureReadTailnet)
  target_link_libraries(test_peer_discovery PRIVATE host)
  add_test(NAME test_peer_discovery COMMAND ${Python3_EXECUTABLE}
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_peer_discovery.py" $<TARGET_FILE:test_peer_discovery>)
  set_tests_properties(test_peer_discovery test_peers_auth PROPERTIES RESOURCE_LOCK peer_https)


  add_executable(test_wgc_seh tests/test_wgc_seh.cpp)
  target_link_libraries(test_wgc_seh PRIVATE media)
  add_test(NAME test_wgc_seh COMMAND test_wgc_seh)

  if(MSVC)
    foreach(_tv_test test_json test_capture_fit test_software_pipeline test_encoder_async test_transfer_path test_miniqr test_tailopus test_lzma_bcj test_wake_on_lan test_direct_network test_input test_stylus test_wheel test_tailnet_serve test_session_bitrate test_transfer_download test_privileged_boundaries test_peers_auth test_peer_discovery test_wgc_seh)
      target_compile_options(${_tv_test} PRIVATE /utf-8)
    endforeach()
  endif()
endif()
