cmake_minimum_required(VERSION 3.20)
project(Parallax VERSION 0.14.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(vrdriver)
add_subdirectory(host)
