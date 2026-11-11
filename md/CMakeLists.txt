add_library(hft_md
  # src/book_builder.cpp
  # src/feed_handler.cpp
  src/synthetic_market.cpp)
add_library(hft::md ALIAS hft_md)
target_include_directories(hft_md PUBLIC include)
target_link_libraries(hft_md PUBLIC hft::core)
hft_target_defaults(hft_md)

# if(HFT_BUILD_TESTS)
#   add_executable(hft_md_tests
#     test/book_test.cpp
#     test/feed_handler_test.cpp
#     test/itch_test.cpp
#     test/moldudp64_test.cpp
#     test/sequencer_test.cpp
#     test/synthetic_market_test.cpp)
#   target_link_libraries(hft_md_tests PRIVATE hft::md GTest::gtest_main)
#   hft_target_defaults(hft_md_tests)
#   gtest_discover_tests(hft_md_tests DISCOVERY_MODE PRE_TEST)
#
#   # The Sequencer and its independent Python model, compared on random streams.
#   add_executable(md_sequencer_driver test/sequencer_driver.cpp)
#   target_link_libraries(md_sequencer_driver PRIVATE hft::md)
#   hft_target_defaults(md_sequencer_driver)
#   find_package(Python3 COMPONENTS Interpreter QUIET)
#   if(Python3_Interpreter_FOUND)
#     add_test(NAME MdSequencer.MatchesTheReferenceModel
#              COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/sequencer_check.py
#                      --driver $<TARGET_FILE:md_sequencer_driver>)
#   endif()
# endif()
