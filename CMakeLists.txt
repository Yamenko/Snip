cmake_minimum_required(VERSION 3.16)
project(snip LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

include(FetchContent)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)

# --- GLFW: системный, third_party/glfw или FetchContent ---
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

# Wayland требует wayland-scanner. Если его нет, не роняем конфигурацию,
# а собираем GLFW только с X11 (на Wayland-сессии приложение работает через XWayland).
option(SNIP_ENABLE_WAYLAND "Включить Wayland-бэкенд GLFW при наличии зависимостей" ON)
if(UNIX AND NOT APPLE)
    if(NOT SNIP_ENABLE_WAYLAND)
        set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
    else()
        set(SNIP_WAYLAND_READY FALSE)
        if(PkgConfig_FOUND)
            pkg_check_modules(SNIP_WAYLAND QUIET
                wayland-client wayland-cursor wayland-egl xkbcommon wayland-protocols)
            find_program(SNIP_WAYLAND_SCANNER wayland-scanner)
            if(SNIP_WAYLAND_FOUND AND SNIP_WAYLAND_SCANNER)
                set(SNIP_WAYLAND_READY TRUE)
            endif()
        endif()
        if(SNIP_WAYLAND_READY)
            set(GLFW_BUILD_WAYLAND ON CACHE BOOL "" FORCE)
        else()
            message(STATUS "Wayland-зависимости неполные: GLFW Wayland-бэкенд отключён")
            set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
        endif()
    endif()
endif()
find_package(glfw3 3.3 QUIET)
if(NOT TARGET glfw)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw/CMakeLists.txt)
        add_subdirectory(third_party/glfw EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(glfw
            GIT_REPOSITORY https://github.com/glfw/glfw.git
            GIT_TAG a74efa0d5628b74adc0426af4c5710e287fa7c2c)
        FetchContent_MakeAvailable(glfw)
    endif()
endif()

# --- ImGui (docking): third_party/imgui или FetchContent ---
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
if(NOT EXISTS ${IMGUI_DIR}/imgui.cpp)
    FetchContent_Declare(imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG 59cd7cafc206d694cc0564d440778af9940ab4be)
    FetchContent_MakeAvailable(imgui)
    set(IMGUI_DIR ${imgui_SOURCE_DIR})
endif()
add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp)
target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends ${IMGUI_DIR}/misc/cpp)
target_link_libraries(imgui PUBLIC glfw OpenGL::GL)

# --- SQLite3 amalgamation: third_party/sqlite3 или FetchContent ---
set(SQLITE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite3)
if(NOT EXISTS ${SQLITE_DIR}/sqlite3.c)
    FetchContent_Declare(sqlite3
        URL https://www.sqlite.org/2024/sqlite-amalgamation-3460100.zip
        URL_HASH SHA256=77823cb110929c2bcb0f5d48e4833b5c59a8a6e40cdea3936b99e199dbbe5784)
    FetchContent_MakeAvailable(sqlite3)
    set(SQLITE_DIR ${sqlite3_SOURCE_DIR})
endif()
add_library(sqlite3 STATIC ${SQLITE_DIR}/sqlite3.c)
target_include_directories(sqlite3 PUBLIC ${SQLITE_DIR})
target_link_libraries(sqlite3 PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
    target_link_libraries(sqlite3 PUBLIC m)
endif()

# --- nlohmann/json: vendored single header или FetchContent ---
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann/json.hpp)
    add_library(nlohmann_json INTERFACE)
    target_include_directories(nlohmann_json INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
else()
    FetchContent_Declare(nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# --- Приложение и тест ---
add_library(snip_core STATIC
    src/SnippetStore.cpp
    src/SnippetStoreCrud.cpp
    src/SnippetStoreBricks.cpp
    src/Transfer.cpp
    src/Json.cpp
    src/JsonModels.cpp
    src/ErrorCatalog.cpp
    src/FileSystem.cpp
    src/Gesture.cpp
    src/BrickPlacement.cpp
    src/BrickCommand.cpp
    src/Localization.cpp
    src/Platform.cpp)
target_include_directories(snip_core PUBLIC include)
target_link_libraries(snip_core PUBLIC sqlite3 nlohmann_json::nlohmann_json)
if(APPLE)
    target_compile_definitions(snip_core PUBLIC GL_SILENCE_DEPRECATION)
endif()

# Fontconfig даёт переносимый поиск системного sans-шрифта с кириллицей.
# Если его нет, Platform.cpp использует встроенный список путей.
if(UNIX AND NOT APPLE)
    if(PkgConfig_FOUND)
        pkg_check_modules(FONTCONFIG QUIET IMPORTED_TARGET fontconfig)
    endif()
    if(TARGET PkgConfig::FONTCONFIG)
        target_compile_definitions(snip_core PRIVATE SNIP_HAVE_FONTCONFIG=1)
        target_link_libraries(snip_core PRIVATE PkgConfig::FONTCONFIG)
        message(STATUS "Fontconfig: включён")
    else()
        message(STATUS "Fontconfig не найден: используются стандартные пути шрифтов")
    endif()
endif()

add_executable(snip WIN32
    src/main.cpp
    src/Gui.cpp
    src/Window.cpp
    src/Appearance.cpp
    src/UI.cpp
    src/UICommon.cpp
    src/UIList.cpp
    src/UICanvas.cpp
    src/UIDialogs.cpp
    src/UISettings.cpp
)
target_link_libraries(snip PRIVATE snip_core imgui glfw OpenGL::GL)
add_custom_command(TARGET snip POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/langs"
        "$<TARGET_FILE_DIR:snip>/langs"
    COMMENT "Копирование языковых файлов"
)

if(MSVC)
    # GUI-подсистема (без консольного окна), но с обычной точкой входа main().
    target_link_options(snip PRIVATE /ENTRY:mainCRTStartup)
endif()

set(SNIP_OWN_TARGETS snip_core snip)
option(SNIP_BUILD_TESTS "Собирать тесты хранилища" ON)
if(SNIP_BUILD_TESTS)
    enable_testing()
    add_executable(snip_store_test tests/store_test.cpp)
    target_link_libraries(snip_store_test PRIVATE snip_core)
    add_test(NAME store COMMAND snip_store_test)
    add_executable(snip_gesture_test tests/gesture_test.cpp)
    target_link_libraries(snip_gesture_test PRIVATE snip_core)
    add_test(NAME gesture COMMAND snip_gesture_test)
    add_executable(snip_localization_test tests/localization_test.cpp)
    target_link_libraries(snip_localization_test PRIVATE snip_core)
    add_test(NAME localization COMMAND snip_localization_test "${CMAKE_CURRENT_SOURCE_DIR}/langs")
    add_executable(snip_json_test tests/json_test.cpp)
    target_link_libraries(snip_json_test PRIVATE snip_core)
    add_test(NAME json COMMAND snip_json_test)
    set_tests_properties(store gesture localization json PROPERTIES TIMEOUT 120)
    list(APPEND SNIP_OWN_TARGETS snip_gesture_test)
    list(APPEND SNIP_OWN_TARGETS snip_store_test)
    list(APPEND SNIP_OWN_TARGETS snip_localization_test)
    list(APPEND SNIP_OWN_TARGETS snip_json_test)
endif()

# Предупреждения только для собственного кода, не для third_party.
foreach(t IN LISTS SNIP_OWN_TARGETS)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4 /utf-8)
        target_compile_definitions(${t} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()
