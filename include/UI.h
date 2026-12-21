// snip — главный интерфейс приложения.

#pragma once

#include <memory>

class SnippetStore;
namespace localization {
class Catalog;
}
namespace ui_detail {
struct State;
}

// Владеет состоянием между кадрами. Экземпляр должен жить не дольше GuiSession.
class Ui final {
public:
    explicit Ui(localization::Catalog& language);
    ~Ui();
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    // Рисует интерфейс в текущем кадре; quit выставляется при «Файл → Выход».
    void draw(SnippetStore& store, bool& quit);

private:
    std::unique_ptr<ui_detail::State> state_;
};
