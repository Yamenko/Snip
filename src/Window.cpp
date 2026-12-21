// snip — окно приложения и сохранение его геометрии в БД.

#include "Window.h"

#include "Platform.h"
#include "Text.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace {

void glfwError(int code, const char* message) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, message);
}

void applyWindowHints() {
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#if defined(__APPLE__)
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif
}

float primaryContentScale() {
    float sx = 1.0f;
    float sy = 1.0f;
    if (GLFWmonitor* monitor = glfwGetPrimaryMonitor(); monitor != nullptr) {
        glfwGetMonitorContentScale(monitor, &sx, &sy);
    }
    return sx > 0.0f ? sx : 1.0f;
}

// Восстанавливает позицию/размер (с поправкой на рабочий стол основного монитора)
// и развёрнутость окна.
void restoreWindowState(GLFWwindow* window, const WindowState& ws) {
    if (GLFWmonitor* monitor = glfwGetPrimaryMonitor(); monitor != nullptr) {
        int mx = 0, my = 0, mw = 0, mh = 0;
        glfwGetMonitorWorkarea(monitor, &mx, &my, &mw, &mh);
        if (mw > 0 && mh > 0) {
            int w = 0, h = 0;
            glfwGetWindowSize(window, &w, &h);
            if (w > mw || h > mh) {
                glfwSetWindowSize(window, std::min(w, mw), std::min(h, mh));
            }
            if (ws.has_pos) {
                // Не даём окну уехать за пределы экрана (например, после смены монитора).
                const int max_x = mx + std::max(0, mw - 120);
                const int max_y = my + std::max(0, mh - 80);
                glfwSetWindowPos(window, std::clamp(ws.x, mx, max_x), std::clamp(ws.y, my, max_y));
            }
        }
    }
    if (ws.maximized) {
        glfwMaximizeWindow(window);
    }
}

} // namespace

GlfwRuntime::GlfwRuntime() {
    glfwSetErrorCallback(glfwError);
    ready_ = glfwInit() == GLFW_TRUE;
}

GlfwRuntime::~GlfwRuntime() {
    if (ready_) {
        glfwTerminate();
    }
}

WindowState loadWindowState(SnippetStore& store) {
    WindowState ws;
    int logical_width = kDefaultWindowWidth;
    int logical_height = kDefaultWindowHeight;

    if (store.isOpen()) {
        int parsed = 0;
        logical_width = std::clamp(
            strutil::parseInt(store.getSetting("window_width", ""), parsed) ? parsed : logical_width,
            320, 10000);
        logical_height = std::clamp(
            strutil::parseInt(store.getSetting("window_height", ""), parsed) ? parsed : logical_height,
            240, 10000);

        const std::string x = store.getSetting("window_x", "");
        const std::string y = store.getSetting("window_y", "");
        if (!x.empty() && !y.empty()) {
            ws.x = strutil::parseInt(x, parsed) ? parsed : 0;
            ws.y = strutil::parseInt(y, parsed) ? parsed : 0;
            ws.has_pos = true;
        }
        ws.maximized = store.getSetting("window_maximized", "0") == "1";
    }

    const float scale = primaryContentScale();
    ws.width = static_cast<int>(std::lround(logical_width * scale));
    ws.height = static_cast<int>(std::lround(logical_height * scale));
    return ws;
}

std::unique_ptr<Window> Window::create(const WindowState& state, std::string& error) {
    applyWindowHints();
    GLFWwindow* handle = glfwCreateWindow(state.width, state.height, kWindowTitle, nullptr, nullptr);
    if (handle == nullptr) {
        error = "Не удалось создать окно GLFW";
        return nullptr;
    }
    restoreWindowState(handle, state);
    glfwMakeContextCurrent(handle);
    glfwSwapInterval(1);
    return std::unique_ptr<Window>(new Window(handle));
}

Window::~Window() {
    if (handle_ != nullptr) {
        glfwDestroyWindow(handle_);
    }
}

void Window::pollEvents() {
    glfwPollEvents();
}

bool Window::shouldClose() const noexcept {
    return glfwWindowShouldClose(handle_) != GLFW_FALSE;
}

float Window::contentScale() const noexcept {
    float sx = 1.0f;
    float sy = 1.0f;
    if (handle_ != nullptr) {
        glfwGetWindowContentScale(handle_, &sx, &sy);
    }
    return sx > 0.0f ? sx : 1.0f;
}

bool Window::saveState(SnippetStore& store) const {
    if (!store.isOpen() || handle_ == nullptr) {
        return false;
    }
    if (glfwGetWindowAttrib(handle_, GLFW_ICONIFIED) == GLFW_TRUE) {
        return true; // свернуть окно могли в момент выхода — геометрию не портим
    }
    const bool maximized = glfwGetWindowAttrib(handle_, GLFW_MAXIMIZED) == GLFW_TRUE;
    std::string log_message;
    bool saved = false;
    if (!maximized) {
        int x = 0, y = 0, w = 0, h = 0;
        glfwGetWindowPos(handle_, &x, &y);
        glfwGetWindowSize(handle_, &w, &h);
        const float scale = contentScale();
        const int logical_w = static_cast<int>(std::lround(w / scale));
        const int logical_h = static_cast<int>(std::lround(h / scale));
        saved = store.runInTransaction([&]() -> bool {
            return store.setSetting("window_x", std::to_string(x)) &&
                   store.setSetting("window_y", std::to_string(y)) &&
                   store.setSetting("window_width", std::to_string(logical_w)) &&
                   store.setSetting("window_height", std::to_string(logical_h)) &&
                   store.setSetting("window_maximized", "0");
        });
        log_message = "Сохранена геометрия окна: x=" + std::to_string(x) +
                      ", y=" + std::to_string(y) +
                      ", ширина=" + std::to_string(logical_w) +
                      ", высота=" + std::to_string(logical_h) +
                      " (логические px)";
    } else {
        saved = store.runInTransaction([&]() -> bool {
            return store.setSetting("window_maximized", "1");
        });
        log_message = "Сохранено состояние окна: развёрнуто";
    }
    if (saved) {
        store.addLog("window", log_message);
    }
    return saved;
}
