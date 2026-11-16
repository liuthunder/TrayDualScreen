cmake_minimum_required(VERSION 3.20)

project(TrayDualScreen VERSION 0.1.0 LANGUAGES CXX)

add_executable(TrayDualScreen WIN32
    src/main.cpp
)

target_compile_features(TrayDualScreen PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(TrayDualScreen PRIVATE /utf-8)
endif()

target_compile_definitions(TrayDualScreen PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(TrayDualScreen PRIVATE shell32 user32)
