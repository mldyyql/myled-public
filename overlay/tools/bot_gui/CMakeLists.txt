cmake_minimum_required(VERSION 3.16)
project(trade_bot_gui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_executable(trade_bot_gui WIN32 main.cpp)
target_link_libraries(trade_bot_gui PRIVATE Qt6::Widgets)
