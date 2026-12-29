add_executable(FourMLauncher
    src/main.cpp
    fourm_launcher.rc
)

target_include_directories(FourMLauncher PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party"
)

target_link_libraries(FourMLauncher PRIVATE
    fourm_shared
    version
    shell32
    advapi32
    ole32
    user32
    gdi32
    gdiplus
)

set_target_properties(FourMLauncher PROPERTIES
    WIN32_EXECUTABLE TRUE
    LINK_FLAGS "/ENTRY:mainCRTStartup"
)
