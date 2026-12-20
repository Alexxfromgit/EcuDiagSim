# Seconds each ctest entry and each test function (QtTest's watchdog) may take. The sanitizer
# build runs several times slower than the others, and hosted runners differ in speed by more
# than half, so it gets twice the time.
if(ECUSIM_SANITIZE)
    set(ECUSIM_TEST_TIMEOUT 600)
else()
    set(ECUSIM_TEST_TIMEOUT 300)
endif()
math(EXPR ECUSIM_TEST_FUNCTION_TIMEOUT_MS "${ECUSIM_TEST_TIMEOUT} * 1000")

# Registers the test executable `name` with ctest. SHARDS n registers n entries that each run
# every n-th test function, each within the timeout (the test uses ECUSIM_TEST_SHARDED_MAIN).
# For suites too long for one sanitizer run.
function(ecusim_register_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "SHARDS" "")
    set(environment "QTEST_FUNCTION_TIMEOUT=${ECUSIM_TEST_FUNCTION_TIMEOUT_MS}")
    if(arg_SHARDS)
        math(EXPR last "${arg_SHARDS} - 1")
        foreach(index RANGE ${last})
            add_test(NAME ${name}_${index} COMMAND ${name})
            set_tests_properties(${name}_${index} PROPERTIES TIMEOUT ${ECUSIM_TEST_TIMEOUT}
                ENVIRONMENT "${environment};ECUSIM_TEST_SHARD=${index}/${arg_SHARDS}")
        endforeach()
    else()
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT ${ECUSIM_TEST_TIMEOUT}
            ENVIRONMENT "${environment}")
    endif()
endfunction()

set(ECUSIM_TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# Adds the Qt Test executable `name` from name.cpp in the calling directory.
function(ecusim_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "SHARDS" "")
    qt_add_executable(${name} ${name}.cpp "${ECUSIM_TESTS_DIR}/TestUtil.h")
    target_include_directories(${name} PRIVATE "${ECUSIM_TESTS_DIR}")
    target_link_libraries(${name} PRIVATE ecusim_core ecusim_options Qt6::Test)
    ecusim_register_test(${name} SHARDS ${arg_SHARDS})
endfunction()

ecusim_add_test(tst_dbc)
ecusim_add_test(tst_isotp)
ecusim_add_test(tst_dtcmanager)
ecusim_add_test(tst_uds)
ecusim_add_test(tst_obd)
ecusim_add_test(tst_vehicle)
ecusim_add_test(tst_vehicle_profiles)
ecusim_add_test(tst_profile_electrical SHARDS 6)
target_compile_definitions(tst_profile_electrical PRIVATE ECUSIM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
ecusim_add_test(tst_vehicle_data)
target_compile_definitions(tst_vehicle_data PRIVATE ECUSIM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
ecusim_add_test(tst_addons)
ecusim_add_test(tst_trace)
ecusim_add_test(tst_scenarios)

# Optional developer tooling only; the app and its builds never need Node/npm.
find_program(ECUSIM_NODE_EXECUTABLE node)
if(ECUSIM_NODE_EXECUTABLE)
    add_test(NAME tst_vehicle_viewer_state
        COMMAND "${ECUSIM_NODE_EXECUTABLE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/vehicle-viewer.test.mjs")
endif()
# The bundled lessons point at their documentation; the test checks those files exist.
target_compile_definitions(tst_scenarios PRIVATE ECUSIM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Validation cases shared with the packager's tests (tests/test_addon_packaging.py).
target_compile_definitions(tst_addons PRIVATE ECUSIM_ADDON_CONFORMANCE="${CMAKE_CURRENT_SOURCE_DIR}/addon-conformance.json")

# The UI's view models, built from the app sources and driven without QML or any GUI module.
if(TARGET Qt6::Qml)
    set(app_dir "${CMAKE_SOURCE_DIR}/src/app")
    qt_add_executable(tst_app tst_app.cpp TestUtil.h
        ${app_dir}/AppController.h ${app_dir}/AppController.cpp
        ${app_dir}/TraceModel.h ${app_dir}/TraceModel.cpp
        ${app_dir}/ScannerViewModel.h ${app_dir}/ScannerViewModel.cpp
        ${app_dir}/UpdateService.h ${app_dir}/UpdateService.cpp)
    target_include_directories(tst_app PRIVATE ${app_dir})
    target_compile_definitions(tst_app PRIVATE ECUSIM_VERSION="${ECUSIM_VERSION}" ECUSIM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_link_libraries(tst_app PRIVATE ecusim_core ecusim_options Qt6::Qml Qt6::Test)
    if(TARGET velopack)
        target_link_libraries(tst_app PRIVATE velopack)
        ecusim_copy_velopack(tst_app)
    endif()
    # Under the sanitizers the whole suite passes the timeout; the functions that wait for a
    # profile's lesson check and the lesson walk-through each land in a different shard.
    ecusim_register_test(tst_app SHARDS 3)
    if(TARGET Qt6::Quick AND TARGET Qt6::QuickControls2)
        qt_add_executable(tst_vehicle_workspace tst_vehicle_workspace.cpp
            ${app_dir}/AppController.h ${app_dir}/AppController.cpp
            ${app_dir}/TraceModel.h ${app_dir}/TraceModel.cpp
            ${app_dir}/ScannerViewModel.h ${app_dir}/ScannerViewModel.cpp
            ${app_dir}/UpdateService.h ${app_dir}/UpdateService.cpp)
        target_include_directories(tst_vehicle_workspace PRIVATE ${app_dir})
        target_compile_definitions(tst_vehicle_workspace PRIVATE ECUSIM_VERSION="${ECUSIM_VERSION}"
            ECUSIM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
            ECUSIM_QML_SOURCE_DIR="${app_dir}/qml")
        target_link_libraries(tst_vehicle_workspace PRIVATE ecusim_core ecusim_options
            Qt6::Quick Qt6::QuickControls2 Qt6::Test)
        if(TARGET velopack)
            target_link_libraries(tst_vehicle_workspace PRIVATE velopack)
            ecusim_copy_velopack(tst_vehicle_workspace)
        endif()
        add_test(NAME tst_vehicle_workspace COMMAND tst_vehicle_workspace)
        set_tests_properties(tst_vehicle_workspace PROPERTIES TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
    endif()
endif()

# Test directories kept outside this repository, for example the tests of privately maintained
# add-on packages. Each holds a CMakeLists.txt that calls ecusim_add_test(); separate several
# directories with ";". ECUSIM_SOURCE_DIR in those tests is this repository.
set(ECUSIM_EXTRA_TEST_DIRS "" CACHE STRING "Additional test source directories, ;-separated")
foreach(dir IN LISTS ECUSIM_EXTRA_TEST_DIRS)
    cmake_path(GET dir FILENAME leaf)
    add_subdirectory("${dir}" "${CMAKE_CURRENT_BINARY_DIR}/extra/${leaf}")
endforeach()
