include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.17.0
  GIT_SHALLOW TRUE
  SYSTEM)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(lob_tests
  map_book_test.cpp
  invariant_test.cpp)
target_link_libraries(lob_tests PRIVATE lob GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(lob_tests)
