add_library(FourMClient SHARED
    src/dllmain.cpp
    src/gtaiv_adapter.cpp
    src/client_network.cpp
    src/client_lua.cpp
    src/nui_host.cpp
    fourm_client.rc
)

set_target_properties(FourMClient PROPERTIES OUTPUT_NAME "FourMClient")

target_include_directories(FourMClient PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/minhook/include"
)

target_link_libraries(FourMClient PRIVATE
    fourm_shared
    minhook
    lua54
    d3d9
    dwmapi
    gdiplus
    version
    ole32
    winmm
)

add_custom_command(TARGET FourMClient POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:FourMClient>
        "$<TARGET_FILE_DIR:FourMClient>/FourM.asi"
)


add_executable(FourMInjector src/injector.cpp fourm_injector.rc)
set_target_properties(FourMInjector PROPERTIES
    WIN32_EXECUTABLE TRUE
    LINK_FLAGS "/ENTRY:wmainCRTStartup"
)

add_executable(FourMClientLuaTest
    ../../tests/client_login.cpp
    src/client_lua.cpp src/nui_host.cpp src/gtaiv_adapter.cpp)
target_include_directories(FourMClientLuaTest PRIVATE include ../../third_party ../../third_party/minhook/include)
target_link_libraries(FourMClientLuaTest PRIVATE fourm_shared minhook lua54 d3d9 dwmapi gdiplus version ole32 winmm)
