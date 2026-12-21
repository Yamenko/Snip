// snip — оконная подсистема: GLFW, окно приложения и сохранение его геометрии.

#pragma once

#include "SnippetStore.h"

#include <memory>
#include <string>

struct GLFWwindow;

inline constexpr int kDefaultWindowWidth = 900;
inline constexpr int kDefaultWindowHeight = 600;
inline constexpr const char* kWindowTitle = "snip — snippet manager";

struct WindowState {
    int x = 0;
    int y = 0;
    int width = 0;   // физические пиксели для glfwCreateWindow
    int height = 0;
    bool has_pos = false;
    bool maximized = false;
};

// Владеет глобальной инициализацией GLFW: конструктор вызывает glfwInit(),
// деструктор — glfwTerminate(). Должен жить дольше Window и GuiSession.
class GlfwRuntime final {
public:
    GlfwRuntime();
    ~GlfwRuntime();
    GlfwRuntime(const GlfwRuntime&) = delete;
    GlfwRuntime& operator=(const GlfwRuntime&) = delete;

    bool ready() const noexcept { return ready_; }

private:
    bool ready_ = false;
};

// RAII-владелец GLFW-окна. Создаётся через create(), не копируется.
class Window final {
public:
    static std::unique_ptr<Window> create(const WindowState& state, std::string& error);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    GLFWwindow* handle() const noexcept { return handle_; }
    static void pollEvents();
    bool shouldClose() const noexcept;
    float contentScale() const noexcept;
    // Атомарно сохраняет геометрию. false — настройки не записаны.
    bool saveState(SnippetStore& store) const;

private:
    explicit Window(GLFWwindow* handle) noexcept : handle_(handle) {}
    GLFWwindow* handle_ = nullptr;
};

// Читает сохранённую геометрию (логические px) и переводит в физические под текущий DPI.
WindowState loadWindowState(SnippetStore& store);
