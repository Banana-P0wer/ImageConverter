cmake_minimum_required(VERSION 3.21)

project(ImageConverter VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

find_package(Qt5 5.15 REQUIRED COMPONENTS Core Gui Widgets Test)
find_package(JPEG REQUIRED)
find_package(PNG REQUIRED)
find_package(WebP CONFIG REQUIRED)

add_library(converter_core
    src/AtomicOutput.cpp
    src/ImageInput.cpp
    src/PngRows.cpp
    src/WebpImage.cpp
    src/JpegEncoder.cpp
    src/JpegRows.cpp
    src/ImageConverter.cpp
    src/RecycleBin.cpp
)
target_include_directories(converter_core PUBLIC src)
if(WIN32)
    # Limit declarations in the Windows headers to Windows 10 1607 (RS1).
    # Precompiled dependencies are checked separately when packaging.
    target_compile_definitions(converter_core PUBLIC
        WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000002)
endif()
target_link_libraries(converter_core PUBLIC Qt5::Core Qt5::Gui
    PRIVATE shell32 ole32 uuid bcrypt JPEG::JPEG PNG::PNG WebP::webp)

add_library(converter_ui
    src/BackgroundTask.cpp
    src/MainWindow.cpp
)
target_link_libraries(converter_ui PUBLIC converter_core Qt5::Widgets)

add_executable(image-converter WIN32
    src/main.cpp
)
target_link_libraries(image-converter PRIVATE converter_ui)
set_target_properties(image-converter PROPERTIES OUTPUT_NAME "ImageConverter")

enable_testing()

add_executable(test_atomic_output tests/TestAtomicOutput.cpp)
target_link_libraries(test_atomic_output PRIVATE converter_core Qt5::Test)
add_test(NAME atomic_output COMMAND test_atomic_output)

add_executable(test_image_converter tests/TestImageConverter.cpp)
target_link_libraries(test_image_converter PRIVATE converter_core Qt5::Test)
add_test(NAME image_converter COMMAND test_image_converter)

add_executable(test_main_window tests/TestMainWindow.cpp)
target_link_libraries(test_main_window PRIVATE converter_ui Qt5::Test)
add_test(NAME main_window COMMAND test_main_window)
