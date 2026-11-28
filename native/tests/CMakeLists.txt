set(NATIVE_TEST_OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/../../artifacts/native-tests")

# This fake is intentionally separate from the real backend bundle. It does not
# perform SDK setup, authenticate, open network connections, or read session data.
add_executable(QuietMusicFakeCore fake_core.cpp)
add_executable(QuietMusicBackendTests backend_tests.cpp ../QuietMusic/backend.cpp)
add_executable(QuietMusicCatalogTests catalog_tests.cpp)
add_executable(QuietMusicUiLifecycleTests ui_lifecycle.cpp ../QuietMusic/app.manifest)
# This target requires an explicit build and an explicit runtime opt-in. It must
# never be added to CTest or made a dependency of any default/CI build target.
add_executable(QuietMusicLiveSmoke EXCLUDE_FROM_ALL live_smoke.cpp ../QuietMusic/backend.cpp)
foreach(target IN ITEMS QuietMusicFakeCore QuietMusicBackendTests QuietMusicCatalogTests QuietMusicLiveSmoke QuietMusicUiLifecycleTests)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_include_directories(${target} PRIVATE ../QuietMusic ../third_party)
  target_compile_definitions(${target} PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /EHsc /guard:cf /sdl)
  target_link_options(${target} PRIVATE /guard:cf)
  set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endforeach()
target_link_libraries(QuietMusicBackendTests PRIVATE shell32 winhttp advapi32 ole32)
set_target_properties(QuietMusicCatalogTests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${NATIVE_TEST_OUTPUT}"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${NATIVE_TEST_OUTPUT}"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${NATIVE_TEST_OUTPUT}")
add_test(NAME native.catalog.fixtures COMMAND QuietMusicCatalogTests)
set_tests_properties(native.catalog.fixtures PROPERTIES
  TIMEOUT 20 WORKING_DIRECTORY "${NATIVE_TEST_OUTPUT}")
target_link_libraries(QuietMusicUiLifecycleTests PRIVATE comctl32 user32 gdi32 shell32)
set_target_properties(QuietMusicUiLifecycleTests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${NATIVE_TEST_OUTPUT}"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${NATIVE_TEST_OUTPUT}"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${NATIVE_TEST_OUTPUT}")
add_test(NAME native.ui.lifecycle COMMAND QuietMusicUiLifecycleTests)
add_test(NAME native.ui.ended_during_search COMMAND QuietMusicUiLifecycleTests ended_busy)
set_tests_properties(native.ui.lifecycle native.ui.ended_during_search PROPERTIES
  TIMEOUT 20 WORKING_DIRECTORY "${NATIVE_TEST_OUTPUT}")
target_link_libraries(QuietMusicLiveSmoke PRIVATE shell32 winhttp advapi32 ole32)
set_target_properties(QuietMusicLiveSmoke PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${NATIVE_TEST_OUTPUT}/../native-live"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${NATIVE_TEST_OUTPUT}/../native-live"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${NATIVE_TEST_OUTPUT}/../native-live")
set_target_properties(QuietMusicFakeCore PROPERTIES
  OUTPUT_NAME amcore
  RUNTIME_OUTPUT_DIRECTORY "${NATIVE_TEST_OUTPUT}/backend"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${NATIVE_TEST_OUTPUT}/backend"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${NATIVE_TEST_OUTPUT}/backend")
set_target_properties(QuietMusicBackendTests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${NATIVE_TEST_OUTPUT}"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${NATIVE_TEST_OUTPUT}"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${NATIVE_TEST_OUTPUT}")
add_dependencies(QuietMusicBackendTests QuietMusicFakeCore)

foreach(scenario IN ITEMS roundtrip safe_error no_account wrong_id malformed oversized shutdown incompatible)
  add_test(NAME "native.backend.${scenario}" COMMAND QuietMusicBackendTests "${scenario}")
  set_tests_properties("native.backend.${scenario}" PROPERTIES
    TIMEOUT 12
    WORKING_DIRECTORY "${NATIVE_TEST_OUTPUT}")
endforeach()
