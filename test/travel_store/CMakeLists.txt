add_executable(TravelStoreTest
  TravelStoreTest.cpp
  ${REPO_ROOT}/lib/TravelCore/BundleV1.cpp
  ${REPO_ROOT}/lib/TravelCore/Sha256.cpp
  ${REPO_ROOT}/lib/TravelCore/TravelStore.cpp
)

target_include_directories(TravelStoreTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${REPO_ROOT}/lib/TravelCore
  ${REPO_ROOT}/test/bundle_v1
)

target_compile_definitions(TravelStoreTest PRIVATE
  BUNDLE_V1_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../bundle_v1/data"
)

target_link_libraries(TravelStoreTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(TravelStoreTest)
