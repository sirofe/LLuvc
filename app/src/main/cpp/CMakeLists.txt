cmake_minimum_required(VERSION 3.22.1)
project(uvczhuan CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_library(LOG_LIB log)

add_library(native-lib SHARED
        jni_bridge.cpp
        uvc_engine.cpp
        frame_pipeline.cpp
        capture_manager.cpp
        http_server.cpp
        jpeg_encoder.cpp
)

target_include_directories(native-lib PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(native-lib
        ${LOG_LIB}
        android
        c++_shared
)

target_compile_options(native-lib PRIVATE
        -Wall
        -Wextra
        -Wno-unused-parameter
)
