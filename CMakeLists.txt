cmake_minimum_required(VERSION 3.22)
project(charmy-obs VERSION 0.4.1 LANGUAGES CXX)

option(CHARMY_SAN "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(CHARMY_TSAN "Build with ThreadSanitizer" OFF)
option(CHARMY_NET "Build the connection, which needs curl" ON)
option(CHARMY_PLUGIN "Build the plugin, which needs OBS, Qt, and the connection" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(charmy_options INTERFACE)
if(MSVC)
  target_compile_options(charmy_options INTERFACE /W4 /WX /w14062 /utf-8 /permissive- /Zc:__cplusplus /Zc:preprocessor) # 4062 is -Wswitch
  # Without the last, a std::mutex made by this compiler crashes in the older
  # Visual C++ runtime a computer may have.
  target_compile_definitions(charmy_options INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
else()
  target_compile_options(charmy_options INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Werror)
endif()
if(CHARMY_SAN)
  target_compile_options(charmy_options INTERFACE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(charmy_options INTERFACE -fsanitize=address,undefined)
elseif(CHARMY_TSAN)
  target_compile_options(charmy_options INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(charmy_options INTERFACE -fsanitize=thread)
endif()

# The core uses the standard library only: no OBS, Qt, or curl.
add_library(charmy_core STATIC
  core/activity.cpp core/animate.cpp core/backoff.cpp core/brings.cpp core/cause.cpp core/coalesce.cpp core/collections.cpp core/command.cpp core/event.cpp
  core/frames.cpp core/json.cpp core/linkflow.cpp core/motion.cpp core/opacity.cpp core/output.cpp core/permissions.cpp
  core/report.cpp core/run.cpp core/server.cpp core/suspend.cpp core/transition.cpp core/watcher.cpp core/watchstate.cpp core/wire.cpp)
if(WIN32)
  target_sources(charmy_core PRIVATE core/file_windows.cpp)
  target_link_libraries(charmy_core PRIVATE mincore) # QueryInterruptTime
else()
  target_sources(charmy_core PRIVATE core/file.cpp)
endif()
set_target_properties(charmy_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(charmy_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(charmy_core PRIVATE charmy_options)

# The connection needs curl and threads, and no OBS or Qt.
if(CHARMY_NET)
  find_package(CURL 7.86 REQUIRED)
  find_package(Threads REQUIRED)
  set(net_sources plugin/connection.cpp plugin/http.cpp plugin/link.cpp plugin/secret.cpp)
  add_library(charmy_net STATIC ${net_sources})
  set_target_properties(charmy_net PROPERTIES POSITION_INDEPENDENT_CODE ON)
  set(net_system)
  if(WIN32)
    set(net_system bcrypt crypt32)
  endif()
  target_link_libraries(charmy_net PUBLIC charmy_core CURL::libcurl Threads::Threads PRIVATE charmy_options ${net_system})
endif()

# The plugin. OBS is not built with a sanitizer, so neither is this.
if(CHARMY_PLUGIN AND CHARMY_NET AND NOT CHARMY_SAN AND NOT CHARMY_TSAN)
  find_package(libobs REQUIRED)
  find_package(obs-frontend-api REQUIRED)
  find_package(Qt6 REQUIRED COMPONENTS Widgets)
  if(libobs_VERSION VERSION_LESS 31.1)
    message(FATAL_ERROR "OBS 31.1 or newer is needed, and this is ${libobs_VERSION}.")
  endif()
  add_library(charmy-obs MODULE
    plugin/controller.cpp plugin/events.cpp plugin/inventory.cpp plugin/opacity.cpp plugin/outputs.cpp plugin/plugin-main.cpp plugin/runner.cpp
    plugin/scenes.cpp plugin/sources.cpp plugin/transform.cpp plugin/window.cpp)
  set_target_properties(charmy-obs PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  target_compile_definitions(charmy-obs PRIVATE CHARMY_VERSION="${PROJECT_VERSION}" QT_NO_CAST_TO_ASCII)
  target_link_libraries(charmy-obs PRIVATE charmy_net OBS::libobs OBS::obs-frontend-api Qt6::Widgets charmy_options)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_link_options(charmy-obs PRIVATE -Wl,-z,defs)
  endif()
  # The folder OBS's plugins folder holds.
  install(TARGETS charmy-obs LIBRARY DESTINATION charmy-obs/bin/64bit)
  install(DIRECTORY data DESTINATION charmy-obs)
  install(FILES LICENSE DESTINATION charmy-obs)
  # "cpack" in the build folder makes the archive that is offered for download.
  if(WIN32)
    install(FILES packaging/README-windows.txt DESTINATION . RENAME README.txt)
    set(CPACK_GENERATOR ZIP)
    set(CPACK_PACKAGE_FILE_NAME "charmy-obs-${PROJECT_VERSION}-windows-x64")
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
    include(CPack)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES packaging/README-linux.txt DESTINATION . RENAME README.txt)
    set(CPACK_GENERATOR TGZ)
    set(CPACK_PACKAGE_FILE_NAME "charmy-obs-${PROJECT_VERSION}-linux-x64")
    set(CPACK_STRIP_FILES ON)
    include(CPack)
  endif()
endif()

include(CTest)
if(BUILD_TESTING)
  find_package(Threads REQUIRED)
  foreach(name json file permissions wire report coalesce backoff server frames linkflow collections command commandrate arrival animate activity
      run motion opacity_choice transition output locale event watchstate cause
      brings eventqueue watcher)
    add_executable(${name}_test tests/${name}_test.cpp)
    target_link_libraries(${name}_test PRIVATE charmy_core charmy_options Threads::Threads)
    target_compile_definitions(${name}_test PRIVATE
      CHARMY_TESTDATA="${CMAKE_CURRENT_SOURCE_DIR}/testdata" CHARMY_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME ${name} COMMAND ${name}_test)
  endforeach()

  if(CHARMY_NET)
    set(net_tests secret)
    if(NOT WIN32) # it takes the place of the C library's name lookup
      list(APPEND net_tests slowdns)
    endif()
    foreach(name ${net_tests})
      add_executable(${name}_test tests/${name}_test.cpp)
      target_link_libraries(${name}_test PRIVATE charmy_net charmy_options)
      add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()

    # The server the connection is tested against. It uses Go's standard
    # library only.
    find_program(GO_EXECUTABLE go)
    if(GO_EXECUTABLE)
      set(wsserver ${CMAKE_CURRENT_BINARY_DIR}/wsserver${CMAKE_EXECUTABLE_SUFFIX})
      add_custom_command(OUTPUT ${wsserver}
        COMMAND ${CMAKE_COMMAND} -E env GOWORK=off
          ${GO_EXECUTABLE} build -C ${CMAKE_CURRENT_SOURCE_DIR}/tests/wsserver -buildvcs=false -o ${wsserver} .
        DEPENDS tests/wsserver/main.go tests/wsserver/go.mod
        VERBATIM)
      add_custom_target(wsserver_build ALL DEPENDS ${wsserver})
      # The same sources with the tests' CA option, which charmy_net has not.
      add_library(charmy_net_testing STATIC ${net_sources})
      target_compile_definitions(charmy_net_testing PUBLIC CHARMY_TESTING)
      target_link_libraries(charmy_net_testing PUBLIC charmy_core CURL::libcurl Threads::Threads PRIVATE charmy_options ${net_system})
      add_executable(connection_test tests/connection_test.cpp)
      add_dependencies(connection_test wsserver_build)
      target_link_libraries(connection_test PRIVATE charmy_net_testing charmy_options)
      target_compile_definitions(connection_test PRIVATE CHARMY_WSSERVER="${wsserver}")
      add_test(NAME connection COMMAND connection_test)
      set_tests_properties(connection PROPERTIES TIMEOUT 300)
    else()
      message(WARNING "Go was not found, so the connection is not tested.")
    endif()
  endif()
endif()
