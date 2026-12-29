add_library(fourm_shared STATIC
    src/udp_socket.cpp
    src/reliable_channel.cpp
    src/replication.cpp
)

target_include_directories(fourm_shared PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third_party"
)

if(WIN32)
    target_link_libraries(fourm_shared PUBLIC ws2_32)
endif()
