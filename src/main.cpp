// snip — композиционный корень приложения.

#include "FileSystem.h"
#include "Gui.h"
#include "Localization.h"
#include "Platform.h"
#include "SnippetStore.h"
#include "UI.h"
#include "Window.h"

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

    // Язык загружается до создания Ui и остаётся общим для интерфейса и
    // каталога ошибок.
    localization::Catalog language;
    language.discover(localization::defaultDirectory());
    const std::string saved_language =
        store.isOpen() ? store.getSetting("ui_language", "en") : std::string("en");
    std::string language_error;
    if (!language.select(saved_language, language_error)) {
        std::string fallback_error;
        language.select("en", fallback_error);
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
    Ui ui(language);
    bool quit = false;
    while (!quit && !window->shouldClose()) {
        Window::pollEvents();
        gui.beginFrame();
        ui.draw(store, quit);
        gui.render(*window);
    }

    // 5. Сохраняем состояние; остальные ресурсы освобождаются в обратном порядке.
    window->saveState(store);
    return EXIT_SUCCESS;
}
