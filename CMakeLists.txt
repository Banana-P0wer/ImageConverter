cmake_minimum_required(VERSION 3.21)

project(ImageConverter VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets Test)

add_library(converter_core
    src/ImageConverter.cpp
)
target_include_directories(converter_core PUBLIC src)
target_link_libraries(converter_core PUBLIC Qt5::Core Qt5::Gui)

add_executable(image-converter WIN32
    src/main.cpp
    src/MainWindow.cpp
)
target_link_libraries(image-converter PRIVATE converter_core Qt5::Widgets)
set_target_properties(image-converter PROPERTIES OUTPUT_NAME "ImageConverter")

enable_testing()

add_executable(test_image_converter tests/TestImageConverter.cpp)
target_link_libraries(test_image_converter PRIVATE converter_core Qt5::Test)
add_test(NAME image_converter COMMAND test_image_converter)

add_executable(test_main_window
    tests/TestMainWindow.cpp
    src/MainWindow.cpp
)
target_include_directories(test_main_window PRIVATE src)
target_link_libraries(test_main_window PRIVATE converter_core Qt5::Widgets Qt5::Test)
add_test(NAME main_window COMMAND test_main_window)
