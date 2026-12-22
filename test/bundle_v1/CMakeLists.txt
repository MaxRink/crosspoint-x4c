add_executable(BundleV1Test
  BundleV1FixtureTest.cpp
  BundleV1ManifestTest.cpp
  Sha256Test.cpp
  ${REPO_ROOT}/lib/TravelCore/BundleV1.cpp
  ${REPO_ROOT}/lib/TravelCore/Sha256.cpp
)

target_include_directories(BundleV1Test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${REPO_ROOT}/lib/TravelCore
)

target_compile_definitions(BundleV1Test PRIVATE
  BUNDLE_V1_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
)

target_link_libraries(BundleV1Test PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(BundleV1Test)
