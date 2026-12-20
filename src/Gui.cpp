// snip — сессия Dear ImGui: контекст, бэкенды и отрисовка кадра.

#include "Gui.h"

#include "Appearance.h"
#include "Platform.h"
#include "Window.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>

namespace {

// Масштаб интерфейса под DPI монитора: шрифты (FontScaleDpi) и отступы (ScaleAllSizes).
void applyDpiScale(float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.FontScaleDpi = scale;
    style.ScaleAllSizes(scale);
}

} // namespace

GuiSession::~GuiSession() {
    if (opengl_backend_) {
        ImGui_ImplOpenGL3_Shutdown();
    }
    if (glfw_backend_) {
        ImGui_ImplGlfw_Shutdown();
    }
    if (context_created_) {
        ImGui::DestroyContext();
    }
}

bool GuiSession::initialize(Window& window, std::string& error) {
    IMGUI_CHECKVERSION();
    if (ImGui::CreateContext() == nullptr) {
        error = "Не удалось создать контекст ImGui";
        return false;
    }
    context_created_ = true;

    ImGuiIO& io = ImGui::GetIO();
    // Открытые окна (редактирование, логи, настройки) можно выносить за пределы
    // главного окна как самостоятельные окна ОС.
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_ViewportsEnable;
    ImGui::StyleColorsDark();
    applyDpiScale(window.contentScale());
    appearance::loadFont(io);

    glfw_backend_ = ImGui_ImplGlfw_InitForOpenGL(window.handle(), true);
    if (!glfw_backend_) {
        error = "Не удалось инициализировать бэкенд ImGui для GLFW";
        return false;
    }
    opengl_backend_ = ImGui_ImplOpenGL3_Init(platform::glslVersion());
    if (!opengl_backend_) {
        error = "Не удалось инициализировать бэкенд ImGui для OpenGL3";
        return false;
    }
    return true;
}

void GuiSession::beginFrame() {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void GuiSession::render(Window& window) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::Render();

    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window.handle(), &width, &height);
    glViewport(0, 0, width, height);
    const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    glClearColor(bg.x, bg.y, bg.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    // Дополнительные окна-вьюпорты, вынесенные за пределы главного.
    if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
        GLFWwindow* backup = glfwGetCurrentContext();
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
        glfwMakeContextCurrent(backup);
    }
    glfwSwapBuffers(window.handle());
}
