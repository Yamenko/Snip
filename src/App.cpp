// snip — жизненный цикл приложения: GLFW, хранилище, окно, ImGui, главный цикл.

#include "App.h"

#include "Appearance.h"
#include "Platform.h"
#include "SnippetStore.h"
#include "UI.h"
#include "Window.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include <cstdio>
#include <cstdlib>

#include <GLFW/glfw3.h>

namespace {

void glfwError(int code, const char* text) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, text);
}

// Масштаб интерфейса под DPI монитора: шрифты (FontScaleDpi) и отступы (ScaleAllSizes).
void applyDpiScale(float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.FontScaleDpi = scale;
    style.ScaleAllSizes(scale);
}

// Освобождение ресурсов ImGui/GLFW/хранилища при неудачной инициализации.
int failAndCleanup(const char* message, SnippetStore& store, GLFWwindow* window,
                   bool glfw_backend_ready) {
    std::fprintf(stderr, "%s\n", message);
    if (glfw_backend_ready) {
        ImGui_ImplGlfw_Shutdown();
    }
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    store.close();
    glfwTerminate();
    return EXIT_FAILURE;
}

} // namespace

namespace app {

int run() {
    glfwSetErrorCallback(glfwError);
    if (glfwInit() == GLFW_FALSE) {
        std::fprintf(stderr, "Не удалось инициализировать GLFW\n");
        return EXIT_FAILURE;
    }

    // Хранилище открываем до создания окна: из него читаются параметры окна.
    SnippetStore store;
    store.init(platform::defaultDbPath());
    if (store.isOpen()) {
        store.addLog("app", "Запуск snip");
    }

    GLFWwindow* window = createAppWindow(loadWindowState(store));
    if (window == nullptr) {
        std::fprintf(stderr, "Не удалось создать окно GLFW\n");
        store.close();
        glfwTerminate();
        return EXIT_FAILURE;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // ViewportsEnable — открытые окна (редактирование, логи, настройки) могут
    // выноситься за пределы главного окна как самостоятельные окна ОС.
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_ViewportsEnable;
    ImGui::StyleColorsDark();
    applyDpiScale(windowContentScale(window));
    appearance::loadFont(io);

    const bool glfw_ok = ImGui_ImplGlfw_InitForOpenGL(window, true);
    const bool gl_ok = glfw_ok && ImGui_ImplOpenGL3_Init(platform::glslVersion());
    if (!gl_ok) {
        return failAndCleanup("Не удалось инициализировать бэкенды ImGui", store, window, glfw_ok);
    }

    bool quit = false;
    while (!quit && glfwWindowShouldClose(window) == GLFW_FALSE) {
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        drawUI(store, quit);

        ImGui::Render();
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        glViewport(0, 0, width, height);
        const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
        glClearColor(bg.x, bg.y, bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        // Отрисовка дополнительных окон-вьюпортов (вынесенных за пределы главного).
        if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
            GLFWwindow* backup = glfwGetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            glfwMakeContextCurrent(backup);
        }
        glfwSwapBuffers(window);
    }

    if (store.isOpen()) {
        store.addLog("app", "Выход из приложения");
    }
    saveWindowState(store, window);
    store.close();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return EXIT_SUCCESS;
}

} // namespace app
