// snip — композиционный корень приложения.

#include "FileSystem.h"
#include "Gui.h"
#include "SnippetStore.h"
#include "UI.h"
#include "Window.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

int main() {
    // 1. Подсистема окон.
    GlfwRuntime glfw;
    if (!glfw.ready()) {
        std::fprintf(stderr, "Не удалось инициализировать GLFW\n");
        return EXIT_FAILURE;
    }

    // 2. Хранилище открываем до окна: из него читаются геометрия и настройки.
    SnippetStore store;
    store.init(file::defaultDatabasePath());
    if (store.isOpen()) {
        store.addLog("app", "Запуск snip");
    }

    // 3. Главное окно и сессия ImGui владеют ресурсами через RAII.
    std::string error;
    std::unique_ptr<Window> window = Window::create(loadWindowState(store), error);
    if (!window) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return EXIT_FAILURE;
    }

    GuiSession gui;
    if (!gui.initialize(*window, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return EXIT_FAILURE;
    }

    // 4. Главный цикл: события → кадр UI → отрисовка.
    Ui ui;
    bool quit = false;
    while (!quit && !window->shouldClose()) {
        Window::pollEvents();
        gui.beginFrame();
        ui.draw(store, quit);
        gui.render(*window);
    }

    // 5. Сохраняем состояние; остальные ресурсы освобождаются в обратном порядке.
    window->saveState(store);
    if (store.isOpen()) {
        store.addLog("app", "Выход из приложения");
    }
    return EXIT_SUCCESS;
}
