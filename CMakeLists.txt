cmake_minimum_required(VERSION 3.28)

set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Apple Silicon architecture for macOS builds")
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version for macOS builds")

project(
    VidChopper
    VERSION 2.0.0
    DESCRIPTION "Qt desktop app for splitting videos into chapter clips with ffmpeg"
    LANGUAGES CXX
)

option(VIDCHOPPER_BUILD_CLI "Build the no-Qt CLI target" ON)
option(VIDCHOPPER_BUILD_MCP "Build the no-Qt stdio MCP server target" ON)
option(VIDCHOPPER_BUILD_GUI "Build the Qt GUI target" ON)
option(VIDCHOPPER_BUILD_TESTS "Build the test targets" ON)
option(VIDCHOPPER_BUILD_QT_TESTS "Build Qt-dependent test targets" OFF)
option(VIDCHOPPER_STATIC_RUNTIME "Link the C++ runtime into the executables, for the Linux package" OFF)
option(VIDCHOPPER_BUILD_FUZZERS "Build the libFuzzer targets in tests/fuzz (Clang only)" OFF)
set(VIDCHOPPER_SANITIZERS "" CACHE STRING "Sanitizers for every target, in the form -fsanitize takes (Clang and GCC)")
set(VIDCHOPPER_DISPLAY_VERSION "2.0.0" CACHE STRING "User-facing version string")

if(APPLE)
    if(NOT "${CMAKE_OSX_ARCHITECTURES}" STREQUAL "arm64")
        message(FATAL_ERROR "VidChopper macOS builds require the arm64 architecture")
    endif()
    if(NOT "${CMAKE_OSX_DEPLOYMENT_TARGET}" VERSION_EQUAL "15.0")
        message(FATAL_ERROR "VidChopper macOS builds require macOS deployment target 15.0")
    endif()
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(VIDCHOPPER_STATIC_RUNTIME)
    # Leaves glibc as the only library the package needs from the system.
    add_link_options(-static-libstdc++ -static-libgcc)
endif()

if(VIDCHOPPER_SANITIZERS)
    add_compile_options("-fsanitize=${VIDCHOPPER_SANITIZERS}" -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_compile_definitions(_GLIBCXX_ASSERTIONS)
    add_link_options("-fsanitize=${VIDCHOPPER_SANITIZERS}")
endif()

function(apply_vidchopper_warnings target_name)
    if(MSVC)
        target_compile_options("${target_name}" PRIVATE /W4 /permissive- /EHsc /MP /utf-8 /Zc:__cplusplus)
    else()
        target_compile_options("${target_name}" PRIVATE -Wall -Wextra -Wpedantic)
        # Leaving out members that keep their default is how designated initializers are used throughout.
        target_compile_options("${target_name}" PRIVATE -Wno-missing-field-initializers)
    endif()
endfunction()

function(apply_vidchopper_display_version target_name)
    target_compile_definitions("${target_name}" PRIVATE VIDCHOPPER_DISPLAY_VERSION="${VIDCHOPPER_DISPLAY_VERSION}")
endfunction()

add_library(vidchopper_core
    src/core/chapter_edit.cpp
    src/core/chapter_edit.hpp
    src/core/chapter_history.cpp
    src/core/chapter_history.hpp
    src/core/chapter_plan.cpp
    src/core/chapter_plan.hpp
    src/core/command_builder.cpp
    src/core/command_builder.hpp
    src/core/encoder_model.cpp
    src/core/encoder_model.hpp
    src/core/enum_utils.hpp
    src/core/frame_time.cpp
    src/core/frame_time.hpp
    src/core/models.hpp
    src/core/process_arguments.cpp
    src/core/process_arguments.hpp
    src/core/ready_marker.cpp
    src/core/ready_marker.hpp
    src/core/string_utils.cpp
    src/core/string_utils.hpp
    src/core/timecode.cpp
    src/core/timecode.hpp
    src/core/types.hpp
)

target_include_directories(vidchopper_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
if(WIN32)
    # CommandLineToArgvW reads the wide command line for utf8_process_arguments.
    target_link_libraries(vidchopper_core PUBLIC shell32)
endif()
apply_vidchopper_display_version(vidchopper_core)
target_compile_features(vidchopper_core PUBLIC cxx_std_20)
apply_vidchopper_warnings(vidchopper_core)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(yaml-cpp CONFIG REQUIRED)

add_library(vidchopper_services
    src/services/child_containment.cpp
    src/services/child_containment.hpp
    src/services/create_only_export.cpp
    src/services/create_only_export.hpp
    src/services/encoder_capability.cpp
    src/services/encoder_capability.hpp
    src/services/export_engine.cpp
    src/services/export_engine.hpp
    src/services/export_planner.cpp
    src/services/export_planner.hpp
    src/services/manifest_writer.cpp
    src/services/manifest_writer.hpp
    src/services/output_reservation.cpp
    src/services/output_reservation.hpp
    src/services/probe_service.cpp
    src/services/probe_service.hpp
    src/services/process_runner.cpp
    src/services/process_runner.hpp
    src/services/reservation_registry.cpp
    src/services/reservation_registry.hpp
    src/services/safe_filesystem.cpp
    src/services/safe_filesystem.hpp
    src/services/still_service.cpp
    src/services/still_service.hpp
    src/services/tool_discovery.cpp
    src/services/tool_discovery.hpp
)

target_include_directories(vidchopper_services PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vidchopper_services PUBLIC vidchopper_core PRIVATE nlohmann_json::nlohmann_json)
apply_vidchopper_display_version(vidchopper_services)
target_compile_features(vidchopper_services PUBLIC cxx_std_20)
apply_vidchopper_warnings(vidchopper_services)

add_library(vidchopper_request
    src/request/batch_resolver.cpp
    src/request/batch_resolver.hpp
    src/request/chapter_config.cpp
    src/request/chapter_config.hpp
    src/request/chapter_source_selection.cpp
    src/request/chapter_source_selection.hpp
    src/request/diagnostics.cpp
    src/request/diagnostics.hpp
    src/request/export_request.hpp
    src/request/request_resolver.cpp
    src/request/request_resolver.hpp
    src/request/settings_resolution.cpp
    src/request/settings_resolution.hpp
)

target_include_directories(vidchopper_request PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vidchopper_request
    PUBLIC vidchopper_core vidchopper_services
    PRIVATE nlohmann_json::nlohmann_json yaml-cpp::yaml-cpp
)
apply_vidchopper_display_version(vidchopper_request)
target_compile_features(vidchopper_request PUBLIC cxx_std_20)
apply_vidchopper_warnings(vidchopper_request)

add_library(vidchopper_acquisition
    src/acquisition/agent_command.cpp
    src/acquisition/agent_command.hpp
    src/acquisition/agent_setup.cpp
    src/acquisition/agent_setup.hpp
    src/acquisition/client_registration.cpp
    src/acquisition/client_registration.hpp
    src/acquisition/config_file.cpp
    src/acquisition/config_file.hpp
    src/acquisition/config_text.hpp
    src/acquisition/config_toml.cpp
    src/acquisition/config_text.cpp
    src/acquisition/install_discovery.cpp
    src/acquisition/install_discovery.hpp
    src/acquisition/install_manifest.cpp
    src/acquisition/install_manifest.hpp
    src/acquisition/mcp_handshake.cpp
    src/acquisition/mcp_handshake.hpp
    src/acquisition/setup_view.cpp
    src/acquisition/setup_view.hpp
    src/acquisition/sha256.cpp
    src/acquisition/sha256.hpp
)

target_include_directories(vidchopper_acquisition PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vidchopper_acquisition
    PUBLIC vidchopper_core vidchopper_services nlohmann_json::nlohmann_json
)
apply_vidchopper_display_version(vidchopper_acquisition)
target_compile_features(vidchopper_acquisition PUBLIC cxx_std_20)
apply_vidchopper_warnings(vidchopper_acquisition)

# What an open window and an agent's program say to each other. The window, the command line and the MCP server share it.
find_package(Threads REQUIRED)
add_library(vidchopper_live
    src/live/launch_app.cpp
    src/live/launch_app.hpp
    src/live/live_client.cpp
    src/live/live_client.hpp
    src/live/live_protocol.cpp
    src/live/live_protocol.hpp
    src/live/live_session.cpp
    src/live/live_session.hpp
    src/live/local_channel.cpp
    src/live/local_channel.hpp
    src/live/planned_settings.cpp
    src/live/planned_settings.hpp
    src/live/window_actions.cpp
    src/live/window_actions.hpp
)

target_include_directories(vidchopper_live PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(vidchopper_live PUBLIC vidchopper_core vidchopper_services nlohmann_json::nlohmann_json Threads::Threads)
if(WIN32)
    # The access rules of the named pipe.
    target_link_libraries(vidchopper_live PUBLIC advapi32)
endif()
apply_vidchopper_display_version(vidchopper_live)
target_compile_features(vidchopper_live PUBLIC cxx_std_20)
apply_vidchopper_warnings(vidchopper_live)

if(VIDCHOPPER_BUILD_CLI)
    add_library(vidchopper_cli
        src/cli/batch_resolver.hpp
        src/cli/chapter_config.hpp
        src/cli/chapter_source_policy.cpp
        src/cli/chapter_source_policy.hpp
        src/cli/cli_app.cpp
        src/cli/cli_app.hpp
        src/cli/cli_arguments.cpp
        src/cli/cli_arguments.hpp
        src/cli/cli_settings.cpp
        src/cli/cli_settings.hpp
        src/cli/command_display.cpp
        src/cli/command_display.hpp
        src/cli/dry_run_renderer.cpp
        src/cli/dry_run_renderer.hpp
        src/cli/live_cli.cpp
        src/cli/live_cli.hpp
        src/cli/safe_cli.cpp
        src/cli/safe_cli.hpp
    )

    target_include_directories(vidchopper_cli PUBLIC "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(vidchopper_cli
        PUBLIC vidchopper_core vidchopper_services vidchopper_request vidchopper_acquisition vidchopper_live
        PRIVATE nlohmann_json::nlohmann_json
    )
    apply_vidchopper_display_version(vidchopper_cli)
    target_compile_features(vidchopper_cli PUBLIC cxx_std_20)
    apply_vidchopper_warnings(vidchopper_cli)

    add_executable(VidChopperCLI src/cli/main.cpp)
    target_link_libraries(VidChopperCLI PRIVATE vidchopper_cli)
    apply_vidchopper_display_version(VidChopperCLI)
    apply_vidchopper_warnings(VidChopperCLI)
    set_target_properties(VidChopperCLI PROPERTIES OUTPUT_NAME "VidChopperCLI")
endif()

if(VIDCHOPPER_BUILD_MCP)
    add_library(vidchopper_mcp
        src/mcp/app.cpp
        src/mcp/app.hpp
        src/mcp/inspection_tools.cpp
        src/mcp/inspection_tools.hpp
        src/mcp/json_rpc.cpp
        src/mcp/json_rpc.hpp
        src/mcp/json_schema.cpp
        src/mcp/json_schema.hpp
        src/mcp/log.cpp
        src/mcp/log.hpp
        src/mcp/plan_store.cpp
        src/mcp/plan_store.hpp
        src/mcp/protocol.cpp
        src/mcp/protocol.hpp
        src/mcp/request_arguments.cpp
        src/mcp/request_arguments.hpp
        src/mcp/run_json.cpp
        src/mcp/run_json.hpp
        src/mcp/run_registry.cpp
        src/mcp/run_registry.hpp
        src/mcp/run_tools.hpp
        src/mcp/run_verification.cpp
        src/mcp/run_verification.hpp
        src/mcp/server.cpp
        src/mcp/server.hpp
        src/mcp/shutdown_signals.cpp
        src/mcp/shutdown_signals.hpp
        src/mcp/stdio_channel.cpp
        src/mcp/stdio_channel.hpp
        src/mcp/tool_capabilities.cpp
        src/mcp/tool_chapters.cpp
        src/mcp/tool_context.cpp
        src/mcp/tool_context.hpp
        src/mcp/tool_plan.cpp
        src/mcp/tool_probe.cpp
        src/mcp/tool_registry.cpp
        src/mcp/tool_registry.hpp
        src/mcp/tool_runs.cpp
        src/mcp/tool_verify.cpp
        src/mcp/window_runs.cpp
        src/mcp/window_runs.hpp
        src/mcp/window_tools.cpp
        src/mcp/window_tools.hpp
    )

    target_include_directories(vidchopper_mcp PUBLIC "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(vidchopper_mcp
        PUBLIC vidchopper_core vidchopper_services vidchopper_request vidchopper_acquisition nlohmann_json::nlohmann_json
    )
    target_link_libraries(vidchopper_mcp PUBLIC vidchopper_live Threads::Threads)
    apply_vidchopper_display_version(vidchopper_mcp)
    target_compile_features(vidchopper_mcp PUBLIC cxx_std_20)
    apply_vidchopper_warnings(vidchopper_mcp)

    add_executable(VidChopperMCP src/mcp/main.cpp)
    target_link_libraries(VidChopperMCP PRIVATE vidchopper_mcp)
    apply_vidchopper_display_version(VidChopperMCP)
    apply_vidchopper_warnings(VidChopperMCP)
    set_target_properties(VidChopperMCP PROPERTIES OUTPUT_NAME "VidChopperMCP")
endif()

include(CTest)
include(GNUInstallDirs)

if(VIDCHOPPER_BUILD_TESTS OR VIDCHOPPER_BUILD_QT_TESTS)
    enable_testing()
endif()

if(VIDCHOPPER_BUILD_TESTS)
    function(add_vidchopper_test target_name source_file label_name)
        add_executable("${target_name}" "${source_file}")
        target_link_libraries("${target_name}" PRIVATE vidchopper_core ${ARGN})
        target_include_directories("${target_name}" PRIVATE "${PROJECT_SOURCE_DIR}/tests")
        apply_vidchopper_display_version("${target_name}")
        apply_vidchopper_warnings("${target_name}")

        add_test(NAME "${label_name}.${target_name}" COMMAND "${target_name}")
        # Exit code 77 is a test that ran and skipped scenarios the system cannot set up, for example symbolic links
        # on a Windows account without Developer Mode (tests/test_links.hpp). CTest reports it as skipped, not passed.
        set_tests_properties("${label_name}.${target_name}"
            PROPERTIES LABELS "${label_name}" SKIP_RETURN_CODE 77)
    endfunction()

    add_vidchopper_test(vidchopper_test_timecode tests/test_timecode.cpp fast)
    add_vidchopper_test(vidchopper_test_timecode_extended tests/test_timecode_extended.cpp fast)
    add_vidchopper_test(vidchopper_test_format_parse_golden tests/test_format_parse_golden.cpp fast)
    add_vidchopper_test(vidchopper_test_chapter_plan tests/test_chapter_plan.cpp fast)
    add_vidchopper_test(vidchopper_test_chapter_history tests/test_chapter_history.cpp fast)
    add_vidchopper_test(vidchopper_test_live_session tests/test_live_session.cpp fast vidchopper_live)
    add_vidchopper_test(vidchopper_test_live_channel tests/test_live_channel.cpp fast vidchopper_live)
    add_vidchopper_test(vidchopper_test_chapter_plan_extended tests/test_chapter_plan_extended.cpp fast)
    add_vidchopper_test(vidchopper_test_chapter_plan_golden tests/test_chapter_plan_golden.cpp fast)
    add_vidchopper_test(vidchopper_test_chapter_edit tests/test_chapter_edit.cpp fast)
    add_vidchopper_test(vidchopper_test_frame_time tests/test_frame_time.cpp fast)
    add_vidchopper_test(vidchopper_test_command_builder tests/test_command_builder.cpp fast)
    add_vidchopper_test(vidchopper_test_command_builder_extended tests/test_command_builder_extended.cpp fast)
    add_vidchopper_test(vidchopper_test_command_builder_golden tests/test_command_builder_golden.cpp fast)
    add_vidchopper_test(vidchopper_test_encoder_model tests/test_encoder_model.cpp fast)
    add_vidchopper_test(vidchopper_test_encoder_capability tests/test_encoder_capability.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_string_utils tests/test_string_utils.cpp fast)
    add_vidchopper_test(vidchopper_test_string_utils_extended tests/test_string_utils_extended.cpp fast)
    add_vidchopper_test(vidchopper_test_models tests/test_models.cpp fast)
    add_vidchopper_test(vidchopper_test_ready_marker tests/test_ready_marker.cpp fast)
    add_vidchopper_test(vidchopper_test_enum_clamp tests/test_enum_clamp.cpp fast)
    add_vidchopper_test(vidchopper_test_demo_launch_options tests/test_demo_launch_options.cpp fast)
    add_vidchopper_test(vidchopper_test_process_runner tests/test_process_runner.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_child_containment tests/test_child_containment.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_tool_discovery tests/test_tool_discovery.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_still_service tests/test_still_service.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_probe_service tests/test_probe_service.cpp fast vidchopper_services)
    add_vidchopper_test(
        vidchopper_test_output_planner_golden tests/test_output_planner_golden.cpp fast vidchopper_services
    )
    add_vidchopper_test(vidchopper_test_export_runner tests/test_export_runner.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_manifest_writer tests/test_manifest_writer.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_links_support tests/test_links_support.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_safe_filesystem tests/test_safe_filesystem.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_output_reservation tests/test_output_reservation.cpp fast vidchopper_services)
    add_vidchopper_test(
        vidchopper_test_output_reservation_scale tests/test_output_reservation_scale.cpp fast vidchopper_services
    )
    add_vidchopper_test(vidchopper_test_create_only_export tests/test_create_only_export.cpp fast vidchopper_services)
    add_vidchopper_test(vidchopper_test_request_diagnostics tests/test_request_diagnostics.cpp fast vidchopper_request)
    add_vidchopper_test(
        vidchopper_test_request_chapter_config tests/test_request_chapter_config.cpp fast vidchopper_request
    )
    add_vidchopper_test(vidchopper_test_request_settings tests/test_request_settings.cpp fast vidchopper_request)
    add_vidchopper_test(vidchopper_test_request_resolver tests/test_request_resolver.cpp fast vidchopper_request)
    add_vidchopper_test(vidchopper_test_sha256 tests/test_sha256.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_config_text tests/test_config_text.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_config_file tests/test_config_file.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_install_manifest tests/test_install_manifest.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_install_discovery tests/test_install_discovery.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_client_registration tests/test_client_registration.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_agent_command tests/test_agent_command.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_agent_setup tests/test_agent_setup.cpp fast vidchopper_acquisition)
    add_vidchopper_test(vidchopper_test_setup_view tests/test_setup_view.cpp fast vidchopper_acquisition)
    if(TARGET vidchopper_cli)
        add_vidchopper_test(vidchopper_test_cli_arguments tests/test_cli_arguments.cpp fast vidchopper_cli)
        add_vidchopper_test(vidchopper_test_cli_settings tests/test_cli_settings.cpp fast vidchopper_cli)
        add_vidchopper_test(vidchopper_test_cli_contract tests/test_cli_contract.cpp fast vidchopper_cli)
        add_vidchopper_test(vidchopper_test_live_cli tests/test_live_cli.cpp fast vidchopper_cli)
        add_vidchopper_test(
            vidchopper_test_safe_cli tests/test_safe_cli.cpp fast vidchopper_cli nlohmann_json::nlohmann_json
        )
        add_vidchopper_test(vidchopper_test_batch_resolver tests/test_batch_resolver.cpp fast vidchopper_cli)
        add_vidchopper_test(vidchopper_test_chapter_config tests/test_chapter_config.cpp fast vidchopper_cli)
        add_vidchopper_test(
            vidchopper_test_chapter_source_policy tests/test_chapter_source_policy.cpp fast vidchopper_cli
        )
    endif()
    if(TARGET vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_json_rpc tests/test_mcp_json_rpc.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_stdio tests/test_mcp_stdio.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_schema tests/test_mcp_schema.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_protocol tests/test_mcp_protocol.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_server tests/test_mcp_server.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_tools tests/test_mcp_tools.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_plan_store tests/test_mcp_plan_store.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_runs tests/test_mcp_runs.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_window_tools tests/test_mcp_window_tools.cpp fast vidchopper_mcp)
        add_vidchopper_test(vidchopper_test_mcp_e2e tests/test_mcp_e2e.cpp slow vidchopper_mcp)
        add_dependencies(vidchopper_test_mcp_e2e VidChopperMCP)
        target_compile_definitions(vidchopper_test_mcp_e2e PRIVATE VIDCHOPPER_MCP_EXECUTABLE="$<TARGET_FILE:VidChopperMCP>")
        add_vidchopper_test(vidchopper_test_mcp_runs_e2e tests/test_mcp_runs_e2e.cpp slow vidchopper_mcp)
        add_dependencies(vidchopper_test_mcp_runs_e2e VidChopperMCP)
        target_compile_definitions(vidchopper_test_mcp_runs_e2e PRIVATE VIDCHOPPER_MCP_EXECUTABLE="$<TARGET_FILE:VidChopperMCP>")
    endif()
    if(TARGET VidChopperCLI)
        add_vidchopper_test(vidchopper_test_cli_e2e tests/test_cli_e2e.cpp slow vidchopper_services)
        add_dependencies(vidchopper_test_cli_e2e VidChopperCLI)
        target_compile_definitions(
            vidchopper_test_cli_e2e PRIVATE VIDCHOPPER_CLI_EXECUTABLE="$<TARGET_FILE:VidChopperCLI>"
        )
    endif()
    if(TARGET vidchopper_mcp AND TARGET VidChopperCLI)
        add_vidchopper_test(vidchopper_test_agent_e2e tests/test_agent_e2e.cpp slow vidchopper_acquisition)
        add_dependencies(vidchopper_test_agent_e2e VidChopperMCP VidChopperCLI)
        target_compile_definitions(vidchopper_test_agent_e2e PRIVATE
            VIDCHOPPER_MCP_EXECUTABLE="$<TARGET_FILE:VidChopperMCP>"
            VIDCHOPPER_CLI_EXECUTABLE="$<TARGET_FILE:VidChopperCLI>")
    endif()
    add_vidchopper_test(vidchopper_test_ffmpeg_integration tests/test_ffmpeg_integration.cpp slow vidchopper_services)
    add_vidchopper_test(vidchopper_test_still_export_match tests/test_still_export_match.cpp slow vidchopper_services)
    if(TARGET vidchopper_cli)
        add_vidchopper_test(
            vidchopper_test_safe_cli_integration tests/test_safe_cli_integration.cpp slow vidchopper_cli
            nlohmann_json::nlohmann_json
        )
    endif()
endif()

if(VIDCHOPPER_BUILD_FUZZERS)
    # Clang's libFuzzer. The preset linux-fuzz instruments every target with fuzzer-no-link; these link its main().
    function(add_vidchopper_fuzzer name)
        add_executable("vidchopper_fuzz_${name}" "tests/fuzz/fuzz_${name}.cpp")
        target_link_libraries("vidchopper_fuzz_${name}" PRIVATE ${ARGN})
        target_link_options("vidchopper_fuzz_${name}" PRIVATE -fsanitize=fuzzer)
        apply_vidchopper_warnings("vidchopper_fuzz_${name}")
    endfunction()

    add_vidchopper_fuzzer(timecode vidchopper_core)
    add_vidchopper_fuzzer(chapter_file vidchopper_request nlohmann_json::nlohmann_json)
    add_vidchopper_fuzzer(settings_file vidchopper_request)
    add_vidchopper_fuzzer(ffprobe_output vidchopper_services nlohmann_json::nlohmann_json)
    add_vidchopper_fuzzer(client_config vidchopper_acquisition)
    add_vidchopper_fuzzer(mcp_request vidchopper_mcp)
endif()

if(VIDCHOPPER_BUILD_GUI)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    set(CMAKE_AUTOUIC ON)

    find_package(Qt6 6.7 REQUIRED COMPONENTS Core Gui Widgets)

    qt_standard_project_setup(REQUIRES 6.7)

    set(VIDCHOPPER_GUI_EXECUTABLE_OPTIONS "")
    set(VIDCHOPPER_PLATFORM_RESOURCES "")
    if(WIN32)
        list(APPEND VIDCHOPPER_PLATFORM_RESOURCES resources/app_icon.rc)
    endif()

    if(APPLE)
        set(VIDCHOPPER_BUNDLE_IDENTIFIER "com.vidchopper.VidChopper")
        set(VIDCHOPPER_BUNDLE_DISPLAY_NAME "VidChopper")
        set(VIDCHOPPER_BUNDLE_CATEGORY "public.app-category.video")
        set(VIDCHOPPER_BUNDLE_COPYRIGHT "Copyright (c) 2026 VidChopper contributors.")
        set(VIDCHOPPER_BUNDLE_EXECUTABLE "VidChopper")
        set(VIDCHOPPER_MACOS_ICON_FILE "VidChopper.icns")
        set(VIDCHOPPER_MACOS_ICON "${PROJECT_SOURCE_DIR}/resources/macos/${VIDCHOPPER_MACOS_ICON_FILE}")
        set(VIDCHOPPER_MACOS_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/VidChopper-Info.plist")

        if(NOT EXISTS "${VIDCHOPPER_MACOS_ICON}")
            message(FATAL_ERROR "Missing macOS application icon: ${VIDCHOPPER_MACOS_ICON}")
        endif()

        configure_file(
            "${PROJECT_SOURCE_DIR}/resources/macos/Info.plist.in"
            "${VIDCHOPPER_MACOS_INFO_PLIST}"
            @ONLY
        )
        set_source_files_properties(
            "${VIDCHOPPER_MACOS_ICON}"
            PROPERTIES
                MACOSX_PACKAGE_LOCATION "Resources"
        )
        list(APPEND VIDCHOPPER_GUI_EXECUTABLE_OPTIONS MACOSX_BUNDLE)
        list(APPEND VIDCHOPPER_PLATFORM_RESOURCES "${VIDCHOPPER_MACOS_ICON}")
    endif()

    # Everything but main(), so a test can open the real window. Each program adds app_icon.qrc itself: a resource in a
    # static library is only there after a call to Q_INIT_RESOURCE.
    qt_add_library(vidchopper_gui STATIC
        src/qt/app_settings.cpp
        src/qt/app_settings.hpp
        src/qt/demo_launch_options.hpp
        src/qt/logging.hpp
        src/qt/path_utils.hpp
        src/qt/services/chapter_document.cpp
        src/qt/services/chapter_document.hpp
        src/qt/services/export_coordinator.cpp
        src/qt/services/export_coordinator.hpp
        src/qt/services/gpu_detector.cpp
        src/qt/services/gpu_detector.hpp
        src/qt/services/mcp_setup_controller.cpp
        src/qt/services/mcp_setup_controller.hpp
        src/qt/services/live_window.cpp
        src/qt/services/live_window.hpp
        src/qt/services/media_tool_checker.cpp
        src/qt/services/media_tool_checker.hpp
        src/qt/services/probe_coordinator.cpp
        src/qt/services/probe_coordinator.hpp
        src/qt/services/session_controller.cpp
        src/qt/services/session_controller.hpp
        src/qt/services/still_loader.cpp
        src/qt/services/still_loader.hpp
        src/qt/theme.cpp
        src/qt/theme.hpp
        src/qt/ui/agent_bar.cpp
        src/qt/ui/agent_bar.hpp
        src/qt/ui/agent_dialog.cpp
        src/qt/ui/agent_dialog.hpp
        src/qt/ui/chapter_list.cpp
        src/qt/ui/chapter_list.hpp
        src/qt/ui/controls.cpp
        src/qt/ui/controls.hpp
        src/qt/ui/cut_view.cpp
        src/qt/ui/cut_view.hpp
        src/qt/ui/demo_automation_controller.cpp
        src/qt/ui/demo_automation_controller.hpp
        src/qt/ui/dialogs.cpp
        src/qt/ui/dialogs.hpp
        src/qt/ui/export_bar.cpp
        src/qt/ui/export_bar.hpp
        src/qt/ui/filmstrip.cpp
        src/qt/ui/filmstrip.hpp
        src/qt/ui/log_view_controller.cpp
        src/qt/ui/log_view_controller.hpp
        src/qt/ui/main_window.cpp
        src/qt/ui/main_window.hpp
        src/qt/ui/main_window_agents.cpp
        src/qt/ui/notice.cpp
        src/qt/ui/notice.hpp
        src/qt/ui/presentation_controller.cpp
        src/qt/ui/presentation_controller.hpp
        src/qt/ui/settings_dialog.cpp
        src/qt/ui/settings_dialog.hpp
        src/qt/ui/start_page.cpp
        src/qt/ui/start_page.hpp
        src/qt/ui/time_text.cpp
        src/qt/ui/time_text.hpp
        src/qt/ui/zoom_policy.cpp
        src/qt/ui/zoom_policy.hpp
    )
    target_include_directories(vidchopper_gui PUBLIC "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(vidchopper_gui PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        vidchopper_core
        vidchopper_services
        vidchopper_request
        vidchopper_acquisition
        vidchopper_live
    )
    apply_vidchopper_display_version(vidchopper_gui)
    apply_vidchopper_warnings(vidchopper_gui)

    qt_add_executable(VidChopper ${VIDCHOPPER_GUI_EXECUTABLE_OPTIONS}
        src/qt/main.cpp
        resources/app_icon.qrc
        ${VIDCHOPPER_PLATFORM_RESOURCES}
    )

    target_link_libraries(VidChopper PRIVATE vidchopper_gui)
    apply_vidchopper_display_version(VidChopper)
    apply_vidchopper_warnings(VidChopper)

    set_target_properties(VidChopper PROPERTIES
        WIN32_EXECUTABLE TRUE
        OUTPUT_NAME "VidChopper"
    )

    if(APPLE)
        set_target_properties(VidChopper PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_BUNDLE_NAME "${VIDCHOPPER_BUNDLE_DISPLAY_NAME}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
            MACOSX_BUNDLE_COPYRIGHT "${VIDCHOPPER_BUNDLE_COPYRIGHT}"
            MACOSX_BUNDLE_GUI_IDENTIFIER "${VIDCHOPPER_BUNDLE_IDENTIFIER}"
            MACOSX_BUNDLE_ICON_FILE "${VIDCHOPPER_MACOS_ICON_FILE}"
            MACOSX_BUNDLE_INFO_PLIST "${VIDCHOPPER_MACOS_INFO_PLIST}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${VIDCHOPPER_DISPLAY_VERSION}"
            MACOSX_RPATH TRUE
            BUILD_WITH_INSTALL_RPATH FALSE
            INSTALL_RPATH "@executable_path/../Frameworks;@loader_path/../Frameworks"
            INSTALL_RPATH_USE_LINK_PATH TRUE
        )

        if(NOT COMMAND qt_generate_deploy_app_script)
            message(FATAL_ERROR "The installed Qt version does not provide app-bundle deployment support")
        endif()

        qt_generate_deploy_app_script(
            TARGET VidChopper
            OUTPUT_SCRIPT VIDCHOPPER_DEPLOY_SCRIPT
            NO_TRANSLATIONS
        )
        install(TARGETS VidChopper
            BUNDLE DESTINATION .
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        )
        install(SCRIPT "${VIDCHOPPER_DEPLOY_SCRIPT}")
    endif()

    if(VIDCHOPPER_BUILD_QT_TESTS)
        find_package(Qt6 6.7 REQUIRED COMPONENTS Test)

        add_executable(vidchopper_test_app_settings
            tests/test_app_settings.cpp
            src/qt/app_settings.cpp
            src/qt/app_settings.hpp
            src/qt/ui/zoom_policy.cpp
            src/qt/ui/zoom_policy.hpp
        )
        target_include_directories(vidchopper_test_app_settings PRIVATE "${PROJECT_SOURCE_DIR}/tests")
        target_link_libraries(vidchopper_test_app_settings PRIVATE Qt6::Core vidchopper_core)
        apply_vidchopper_display_version(vidchopper_test_app_settings)
        apply_vidchopper_warnings(vidchopper_test_app_settings)
        add_test(NAME qt.vidchopper_test_app_settings COMMAND vidchopper_test_app_settings)
        set_tests_properties(qt.vidchopper_test_app_settings PROPERTIES LABELS "qt")

        add_executable(vidchopper_test_chapter_document
            tests/test_chapter_document.cpp
            src/qt/services/chapter_document.cpp
            src/qt/services/chapter_document.hpp
        )
        target_include_directories(vidchopper_test_chapter_document PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_chapter_document PRIVATE
            Qt6::Core
            Qt6::Gui
            Qt6::Test
            vidchopper_core
        )
        apply_vidchopper_display_version(vidchopper_test_chapter_document)
        apply_vidchopper_warnings(vidchopper_test_chapter_document)
        add_test(NAME qt.vidchopper_test_chapter_document COMMAND vidchopper_test_chapter_document)
        set_tests_properties(qt.vidchopper_test_chapter_document PROPERTIES
            LABELS "qt"
        )

        add_executable(vidchopper_test_live_window tests/test_live_window.cpp resources/app_icon.qrc)
        target_include_directories(vidchopper_test_live_window PRIVATE "${PROJECT_SOURCE_DIR}/tests")
        target_link_libraries(vidchopper_test_live_window PRIVATE vidchopper_gui Qt6::Test)
        apply_vidchopper_display_version(vidchopper_test_live_window)
        apply_vidchopper_warnings(vidchopper_test_live_window)
        add_test(NAME qt.vidchopper_test_live_window COMMAND vidchopper_test_live_window)
        # It measures how fast an edit is painted, which says nothing while other tests keep the computer busy.
        set_tests_properties(qt.vidchopper_test_live_window PROPERTIES
            LABELS "qt"
            RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            SKIP_RETURN_CODE 77
        )

        add_executable(vidchopper_test_still_loader
            tests/test_still_loader.cpp
            src/qt/services/still_loader.cpp
            src/qt/services/still_loader.hpp
        )
        target_include_directories(vidchopper_test_still_loader PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_still_loader PRIVATE
            Qt6::Core
            Qt6::Gui
            vidchopper_services
        )
        apply_vidchopper_display_version(vidchopper_test_still_loader)
        apply_vidchopper_warnings(vidchopper_test_still_loader)
        add_test(NAME qt.vidchopper_test_still_loader COMMAND vidchopper_test_still_loader)
        set_tests_properties(qt.vidchopper_test_still_loader PROPERTIES
            LABELS "qt"
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )

        add_executable(vidchopper_test_log_view_controller
            tests/test_log_view_controller.cpp
            src/qt/ui/log_view_controller.cpp
            src/qt/ui/log_view_controller.hpp
        )
        target_include_directories(vidchopper_test_log_view_controller PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_log_view_controller PRIVATE
            Qt6::Core
            Qt6::Gui
            Qt6::Widgets
        )
        apply_vidchopper_display_version(vidchopper_test_log_view_controller)
        apply_vidchopper_warnings(vidchopper_test_log_view_controller)
        add_test(NAME qt.vidchopper_test_log_view_controller COMMAND vidchopper_test_log_view_controller)
        # Drawn off screen, so that it also passes on a computer without a display.
        set_tests_properties(qt.vidchopper_test_log_view_controller PROPERTIES
            LABELS "qt"
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )

        add_executable(vidchopper_test_probe_coordinator
            tests/test_probe_coordinator.cpp
            src/qt/services/probe_coordinator.cpp
            src/qt/services/probe_coordinator.hpp
        )
        target_include_directories(vidchopper_test_probe_coordinator PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_probe_coordinator PRIVATE
            Qt6::Core
            Qt6::Test
            vidchopper_services
        )
        apply_vidchopper_display_version(vidchopper_test_probe_coordinator)
        apply_vidchopper_warnings(vidchopper_test_probe_coordinator)
        add_test(NAME qt.vidchopper_test_probe_coordinator COMMAND vidchopper_test_probe_coordinator)
        set_tests_properties(qt.vidchopper_test_probe_coordinator PROPERTIES LABELS "qt")

        add_executable(vidchopper_test_export_coordinator
            tests/test_export_coordinator.cpp
            src/qt/services/export_coordinator.cpp
            src/qt/services/export_coordinator.hpp
        )
        target_include_directories(vidchopper_test_export_coordinator PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_export_coordinator PRIVATE
            Qt6::Core
            Qt6::Test
            vidchopper_services
        )
        apply_vidchopper_display_version(vidchopper_test_export_coordinator)
        apply_vidchopper_warnings(vidchopper_test_export_coordinator)
        add_test(NAME qt.vidchopper_test_export_coordinator COMMAND vidchopper_test_export_coordinator)
        set_tests_properties(qt.vidchopper_test_export_coordinator PROPERTIES LABELS "qt")

        add_executable(vidchopper_test_gpu_detector
            tests/test_gpu_detector.cpp
            src/qt/services/gpu_detector.cpp
            src/qt/services/gpu_detector.hpp
        )
        target_include_directories(vidchopper_test_gpu_detector PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_gpu_detector PRIVATE
            Qt6::Core
            vidchopper_services
        )
        apply_vidchopper_display_version(vidchopper_test_gpu_detector)
        apply_vidchopper_warnings(vidchopper_test_gpu_detector)
        add_test(NAME qt.vidchopper_test_gpu_detector COMMAND vidchopper_test_gpu_detector)
        set_tests_properties(qt.vidchopper_test_gpu_detector PROPERTIES LABELS "qt")

        add_executable(vidchopper_test_gui_resources
            tests/test_gui_resources.cpp
            resources/app_icon.qrc
        )
        target_link_libraries(vidchopper_test_gui_resources PRIVATE Qt6::Core Qt6::Gui)
        apply_vidchopper_warnings(vidchopper_test_gui_resources)
        add_test(NAME qt.vidchopper_test_gui_resources COMMAND vidchopper_test_gui_resources)
        set_tests_properties(qt.vidchopper_test_gui_resources PROPERTIES LABELS "qt")

        add_executable(vidchopper_test_mcp_setup_controller
            tests/test_mcp_setup_controller.cpp
            src/qt/services/mcp_setup_controller.cpp
            src/qt/services/mcp_setup_controller.hpp
        )
        target_include_directories(vidchopper_test_mcp_setup_controller PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_mcp_setup_controller PRIVATE
            Qt6::Core
            Qt6::Test
            vidchopper_acquisition
        )
        apply_vidchopper_display_version(vidchopper_test_mcp_setup_controller)
        apply_vidchopper_warnings(vidchopper_test_mcp_setup_controller)
        add_test(NAME qt.vidchopper_test_mcp_setup_controller COMMAND vidchopper_test_mcp_setup_controller)
        set_tests_properties(qt.vidchopper_test_mcp_setup_controller PROPERTIES LABELS "qt")

        add_executable(vidchopper_test_agent_dialog
            tests/test_agent_dialog.cpp
            src/qt/theme.cpp
            src/qt/theme.hpp
            resources/app_icon.qrc
            src/qt/services/mcp_setup_controller.cpp
            src/qt/services/mcp_setup_controller.hpp
            src/qt/ui/agent_dialog.cpp
            src/qt/ui/agent_dialog.hpp
            src/qt/ui/controls.cpp
            src/qt/ui/controls.hpp
        )
        target_include_directories(vidchopper_test_agent_dialog PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_agent_dialog PRIVATE
            Qt6::Core
            Qt6::Gui
            Qt6::Widgets
            Qt6::Test
            vidchopper_acquisition
        )
        apply_vidchopper_display_version(vidchopper_test_agent_dialog)
        apply_vidchopper_warnings(vidchopper_test_agent_dialog)
        add_test(NAME qt.vidchopper_test_agent_dialog COMMAND vidchopper_test_agent_dialog)
        # The screen is drawn off screen, so the test never opens a window on the machine running it.
        set_tests_properties(qt.vidchopper_test_agent_dialog PROPERTIES
            LABELS "qt"
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )

        add_executable(vidchopper_test_controls
            tests/test_controls.cpp
            src/qt/theme.cpp
            src/qt/theme.hpp
            resources/app_icon.qrc
            src/qt/ui/controls.cpp
            src/qt/ui/controls.hpp
        )
        target_include_directories(vidchopper_test_controls PRIVATE
            "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/tests"
        )
        target_link_libraries(vidchopper_test_controls PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets vidchopper_core)
        apply_vidchopper_display_version(vidchopper_test_controls)
        apply_vidchopper_warnings(vidchopper_test_controls)
        add_test(NAME qt.vidchopper_test_controls COMMAND vidchopper_test_controls)
        # Drawn off screen, so that it also passes on a computer without a display.
        set_tests_properties(qt.vidchopper_test_controls PROPERTIES
            LABELS "qt"
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
    endif()
endif()
