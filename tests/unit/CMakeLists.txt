cmake_minimum_required(VERSION 3.20)
project(viv_controller_unit_tests CXX)

# Builds the controller's pure C++ (everything that doesn't include ESPHome headers) for the
# PC and runs it under doctest. The device builds exactly the same files.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(VIV_COVERAGE "Build with coverage instrumentation" OFF)
option(VIV_WERROR "Treat warnings as errors" ON)
option(VIV_SANITIZE "Build with address and undefined-behaviour sanitisers" OFF)

# doctest 2.4.11 asks for CMake < 3.5 compatibility, which CMake 4 dropped.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
include(FetchContent)
FetchContent_Declare(
  doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG ae7a13539fb71f270b87eb2e874fbac80bc8dda2  # v2.4.11
)
FetchContent_MakeAvailable(doctest)

set(COMPONENTS ${CMAKE_CURRENT_SOURCE_DIR}/../../components)

add_library(viv_core STATIC
  ${COMPONENTS}/viv_core/box_cooling.cpp
  ${COMPONENTS}/viv_core/calibration.cpp
  ${COMPONENTS}/viv_core/cron.cpp
  ${COMPONENTS}/viv_core/buzzer_policy.cpp
  ${COMPONENTS}/viv_core/controller.cpp
  ${COMPONENTS}/viv_core/job_list.cpp
  ${COMPONENTS}/viv_core/jobs.cpp
  ${COMPONENTS}/viv_core/lamp_check.cpp
  ${COMPONENTS}/viv_core/link_health.cpp
  ${COMPONENTS}/viv_core/output_stage.cpp
  ${COMPONENTS}/viv_core/power_curve.cpp
  ${COMPONENTS}/viv_core/probe_poll.cpp
  ${COMPONENTS}/viv_core/relay_check.cpp
  ${COMPONENTS}/viv_core/rlog.cpp
  ${COMPONENTS}/viv_core/schedule.cpp
  ${COMPONENTS}/viv_core/self_tune.cpp
  ${COMPONENTS}/viv_core/text.cpp
  ${COMPONENTS}/viv_core/watch_config.cpp
  ${COMPONENTS}/viv_core/watch_logic.cpp
  ${COMPONENTS}/viv_core/watch_radio.cpp
  ${COMPONENTS}/viv_core/watch_sync.cpp
  ${COMPONENTS}/viv_core/watch_wire.cpp
  ${COMPONENTS}/viv_core/zone_guard.cpp
  ${COMPONENTS}/viv_core/zone_list.cpp
  ${COMPONENTS}/viv_core/zone_math.cpp
  ${COMPONENTS}/viv_core/zone_probes.cpp
)
target_include_directories(viv_core PUBLIC ${COMPONENTS}/viv_core)
target_compile_options(viv_core PUBLIC -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
if(VIV_WERROR)
  target_compile_options(viv_core PUBLIC -Werror)
endif()

if(VIV_COVERAGE)
  target_compile_options(viv_core PUBLIC --coverage -O0 -g)
  target_link_options(viv_core PUBLIC --coverage)
endif()
if(VIV_SANITIZE)
  target_compile_options(viv_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(viv_core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(unit_tests
  main.cpp
  test_box_cooling.cpp
  test_calibration.cpp
  test_cron.cpp
  test_buzzer_policy.cpp
  test_controller.cpp
  test_link_health.cpp
  test_job_list.cpp
  test_jobs.cpp
  test_lamp_check.cpp
  test_modbus_sniff.cpp
  test_output_stage.cpp
  test_power_curve.cpp
  test_probe_poll.cpp
  test_relay_check.cpp
  test_rlog.cpp
  test_schedule.cpp
  test_self_tune.cpp
  test_text.cpp
  test_watch_config.cpp
  test_watch_logic.cpp
  test_watch_radio.cpp
  test_watch_sync.cpp
  test_watch_wire.cpp
  test_zone_guard.cpp
  test_zone_list.cpp
  test_zone_math.cpp
  test_zone_probes.cpp
)
target_link_libraries(unit_tests PRIVATE viv_core doctest::doctest)

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)
