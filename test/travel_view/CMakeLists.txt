add_executable(TravelViewTest
  DisplayPolicyTest.cpp
  PrivacyPolicyTest.cpp
  ${REPO_ROOT}/lib/TravelCore/DisplayPolicy.cpp
  ${REPO_ROOT}/lib/TravelCore/BundleV1.cpp
  ${REPO_ROOT}/lib/TravelCore/Sha256.cpp
  ${REPO_ROOT}/lib/TravelCore/SleepDisplayPolicy.cpp
)

target_include_directories(TravelViewTest PRIVATE
  ${REPO_ROOT}/lib/TravelCore
)

target_compile_definitions(TravelViewTest PRIVATE
  TRAVEL_VIEW_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../bundle_v1/data"
)

target_link_libraries(TravelViewTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(TravelViewTest)
