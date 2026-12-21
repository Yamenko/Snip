// snip — композиционный корень приложения.

#include "FileSystem.h"
#include "Gui.h"
#include "Platform.h"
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
        platform::showFatalError("Не удалось инициализировать GLFW");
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
        platform::showFatalError(error);
        return EXIT_FAILURE;
    }

    GuiSession gui;
    if (!gui.initialize(*window, error)) {
        platform::showFatalError(error);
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
    if (!window->saveState(store) && store.isOpen()) {
        const std::string error = store.lastError();
        store.addLog("window", "Не удалось сохранить геометрию окна: " + error, true);
    }
    if (store.isOpen()) {
        store.addLog("app", "Выход из приложения");
    }
    return EXIT_SUCCESS;
}
