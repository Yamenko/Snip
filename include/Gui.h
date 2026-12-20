// snip — сессия Dear ImGui: контекст, бэкенды и отрисовка кадра.

#pragma once

#include <string>

class Window;
struct ImGuiIO;

class GuiSession final {
public:
    GuiSession() = default;
    ~GuiSession();
    GuiSession(const GuiSession&) = delete;
    GuiSession& operator=(const GuiSession&) = delete;

    // Создаёт контекст, применяет стиль/DPI/шрифт и подключает GLFW + OpenGL3.
    bool initialize(Window& window, std::string& error);
    void beginFrame();
    void render(Window& window);

private:
    bool context_created_ = false;
    bool glfw_backend_ = false;
    bool opengl_backend_ = false;
};
