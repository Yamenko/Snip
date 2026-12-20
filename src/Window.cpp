// snip — окно приложения и сохранение его геометрии в БД.

#include "Window.h"

#include "Platform.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>

namespace {

int parseSetting(const std::string& value, int fallback) {
    int result = 0;
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), result);
    return ec == std::errc() && end == value.data() + value.size() ? result : fallback;
}

// Восстанавливает позицию/размер (с поправкой на рабочий стол основного монитора)
// и развёрнутость окна.
void restoreWindowState(GLFWwindow* window, const WindowState& ws) {
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    if (monitor != nullptr) {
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

WindowState loadWindowState(SnippetStore& store) {
    WindowState ws;
    int logical_width = platform::kWindowWidth;
    int logical_height = platform::kWindowHeight;

    if (store.isOpen()) {
        logical_width = std::clamp(parseSetting(store.getSetting("window_width", ""), logical_width), 320, 10000);
        logical_height = std::clamp(parseSetting(store.getSetting("window_height", ""), logical_height), 240, 10000);

        const std::string x = store.getSetting("window_x", "");
        const std::string y = store.getSetting("window_y", "");
        if (!x.empty() && !y.empty()) {
            ws.x = parseSetting(x, 0);
            ws.y = parseSetting(y, 0);
            ws.has_pos = true;
        }
        ws.maximized = store.getSetting("window_maximized", "0") == "1";
    }

    const float scale = platform::primaryContentScale();
    ws.width = static_cast<int>(std::lround(logical_width * scale));
    ws.height = static_cast<int>(std::lround(logical_height * scale));
    return ws;
}

GLFWwindow* createAppWindow(const WindowState& ws) {
    platform::applyWindowHints();
    GLFWwindow* window = glfwCreateWindow(ws.width, ws.height, platform::kWindowTitle, nullptr, nullptr);
    if (window == nullptr) {
        return nullptr;
    }
    restoreWindowState(window, ws);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    return window;
}

float windowContentScale(GLFWwindow* window) {
    float sx = 1.0f;
    float sy = 1.0f;
    if (window != nullptr) {
        glfwGetWindowContentScale(window, &sx, &sy);
    }
    return sx > 0.0f ? sx : 1.0f;
}

void saveWindowState(SnippetStore& store, GLFWwindow* window) {
    if (!store.isOpen() || window == nullptr) {
        return;
    }
    if (glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_TRUE) {
        return; // свернуть окно могли в момент выхода — геометрию не портим
    }
    const bool maximized = glfwGetWindowAttrib(window, GLFW_MAXIMIZED) == GLFW_TRUE;
    if (!maximized) {
        int x = 0, y = 0, w = 0, h = 0;
        glfwGetWindowPos(window, &x, &y);
        glfwGetWindowSize(window, &w, &h);
        const float scale = windowContentScale(window);
        const int logical_w = static_cast<int>(std::lround(w / scale));
        const int logical_h = static_cast<int>(std::lround(h / scale));
        store.setSetting("window_x", std::to_string(x));
        store.setSetting("window_y", std::to_string(y));
        store.setSetting("window_width", std::to_string(logical_w));
        store.setSetting("window_height", std::to_string(logical_h));
        store.setSetting("window_maximized", "0");
        store.addLog("window", "Сохранена геометрия окна: x=" + std::to_string(x) +
                                   ", y=" + std::to_string(y) +
                                   ", ширина=" + std::to_string(logical_w) +
                                   ", высота=" + std::to_string(logical_h) +
                                   " (логические px)");
    } else {
        store.setSetting("window_maximized", "1");
        store.addLog("window", "Сохранено состояние окна: развёрнуто");
    }
}
