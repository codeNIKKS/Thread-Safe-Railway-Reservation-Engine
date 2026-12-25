cmake_minimum_required(VERSION 3.10)
project(TrainReservationSystem VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Source files
add_executable(TrainReservationSim main.cpp)

# Thread linkage
find_package(Threads REQUIRED)
target_link_libraries(TrainReservationSim PRIVATE Threads::Threads)
