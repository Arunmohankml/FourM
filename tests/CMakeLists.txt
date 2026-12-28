add_executable(fourm_unit_tests
    test_protocol.cpp
    "../server/src/account.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../server/src/config.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../server/src/logger.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../server/src/http_discovery.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../server/src/resource_manager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../server/src/server.cpp"
)

target_include_directories(fourm_unit_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../server/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party"
)

target_link_libraries(fourm_unit_tests PRIVATE fourm_shared lua54)
add_test(NAME fourm_unit_tests COMMAND fourm_unit_tests)
target_compile_definitions(fourm_unit_tests PRIVATE FOURM_ROOT="${PROJECT_SOURCE_DIR}")
