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
  ${COMPONENTS}/viv_control/buzzer_policy.cpp
  ${COMPONENTS}/viv_control/controller.cpp
  ${COMPONENTS}/viv_control/lamp_check.cpp
  ${COMPONENTS}/viv_control/output_stage.cpp
  ${COMPONENTS}/viv_control/power_curve.cpp
  ${COMPONENTS}/viv_control/relay_check.cpp
  ${COMPONENTS}/viv_control/self_tune.cpp
  ${COMPONENTS}/viv_control/text.cpp
  ${COMPONENTS}/viv_control/zone_guard.cpp
  ${COMPONENTS}/viv_control/zone_math.cpp
  ${COMPONENTS}/reptile_schedule/jobs.cpp
  ${COMPONENTS}/reptile_schedule/rlog.cpp
  ${COMPONENTS}/reptile_schedule/schedule.cpp
  ${COMPONENTS}/rs485_watch/watch_logic.cpp
)
target_include_directories(viv_core PUBLIC
  ${COMPONENTS}/viv_control
  ${COMPONENTS}/reptile_schedule
  ${COMPONENTS}/rs485_watch
)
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
  test_buzzer_policy.cpp
  test_controller.cpp
  test_jobs.cpp
  test_lamp_check.cpp
  test_modbus_sniff.cpp
  test_output_stage.cpp
  test_power_curve.cpp
  test_relay_check.cpp
  test_rlog.cpp
  test_schedule.cpp
  test_self_tune.cpp
  test_text.cpp
  test_watch_logic.cpp
  test_zone_guard.cpp
  test_zone_math.cpp
)
target_link_libraries(unit_tests PRIVATE viv_core doctest::doctest)

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)
