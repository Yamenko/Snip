# snip — менеджер сниппетов

Десктопное хранилище Linux-команд с копированием в один клик.
Стек: C++17, Dear ImGui (docking), GLFW, OpenGL3, SQLite3 (amalgamation), CMake.

## Возможности (MVP)

- Список сниппетов в виде готовых блоков: название, превью команды, теги, счётчик
  использований (если название совпадает с командой — показывается одна строка).
- Левый клик по блоку копирует команду в буфер обмена и увеличивает `use_count`;
  правый клик — «Редактировать» / «Удалить» (удаление с подтверждением).
- Добавление — inline-строка внизу списка (без кнопки и отдельного окна): ввели
  название или команду, нажали Enter — строка сразу становится блоком-сниппетом
  в активной закладке; фокус остаётся для следующей строки. Подробные название,
  тело и теги задаются потом через правый клик → «Редактировать».
- Поиск — кнопка «Поиск» в верхнем баре открывает строку поиска (и закрывает её
  крестиком); фильтрация в реальном времени по названию и телу команды без учёта
  регистра (ASCII + русская кириллица) внутри активной закладки.
- Ручной порядок: блоки можно перетаскивать мышью (за левую кнопку) в пределах
  активной закладки; порядок хранится отдельно для каждой пары закладка–сниппет
  (`bookmark_snippets.position`) и не меняется в других закладках. Старые БД
  мигрируют порядок из `snippets.position`. Новые сниппеты добавляются в конец,
  левый клик по-прежнему копирует (без перетаскивания).
  При активном поиске перетаскивание отключено (чтобы не переставлять часть списка).
  `use_count` отображается на блоке, но порядок больше не сортируется по частоте.
- Хранение в `~/.local/share/snip/snippets.db` (учитывается `$XDG_DATA_HOME`).
- Меню **«Файл»** (новый сниппет, новая закладка, выход) и **«Настройки» → «Внешний вид...»**:
  цвет фона, цвет шрифта, размер шрифта (12–40 px), сброс настроек.
- **Журнал событий** хранится в БД (таблица `logs`): время события в миллисекундах,
  уровень `INFO`/`ERROR`, действие (`copy`, `add`, `update`, `delete`, `reorder`,
  `bookmark`, `settings`, `window`, `app`, `list`), сообщение и флаг ошибки. Вверху
  окна строка статуса больше не показывается. Просмотр: **«О программе» → «Логи...»** —
  таблица (время, уровень, действие, сообщение), фильтр «Только ошибки» и страницы
  по 25 записей (новые сверху).
- **Закладки** — именованные коллекции-вкладки сверху (как открытые файлы в VS Code):
  переключение кликом, `+` — новая закладка, правый клик по вкладке — переименовать/удалить.
  В активной закладке показываются только её сниппеты; новый сниппет сразу добавляется
  в активную закладку. При удалении закладки её сниппеты переносятся в другую;
  последнюю закладку удалить нельзя. По умолчанию создаётся закладка «Общие».
- Интерфейс масштабируется под DPI монитора (на 4K/200% шрифт и отступы крупнее).
- Позиция, размер и развёрнутость окна сохраняются в таблице `settings` при выходе
  и восстанавливаются при следующем запуске (с поправкой на границы экрана).
- **Окна** (редактирование, настройки, логи, закладки, подтверждения) — обычные
  перемещаемые окна ImGui с multi-viewport: их можно выносить за пределы главного
  окна как самостоятельные окна ОС. Закрываются крестиком, кнопкой или **Esc**
  (Esc также закрывает строку поиска в главном окне).
- **Экспорт/импорт JSON**: «Файл → Экспорт в JSON...» / «Импорт из JSON...» открывают
  окно с путём к файлу (по умолчанию `snip-snippets.json` в текущем каталоге).
  Экспортируются закладки и все сниппеты (`title`, `body`, `tags`, `bookmarks`,
  `use_count`, `created_at`, `last_used`). Импорт создаёт недостающие закладки,
  пропускает дубликаты по паре `title`+`body` (не перезаписывая их содержимое, но
  восстанавливая недостающие связи с закладками), восстанавливает теги, принадлежность
  закладкам и статистику. Импорт проверяет формат `snip-snippets` версии 1, выполняется
  одной транзакцией (всё или ничего) и принимает файлы до 64 МиБ. Экспорт пишет
  временный файл рядом с целью и атомарно заменяет его после успешной записи; пути
  передаются в UTF-8, включая кириллицу. События экспорта/импорта пишутся в журнал
  (`action=transfer`).
- **«О программе»** — всегда последний пункт меню; внутри версия и кнопка «Логи...».
- **Windows-сборка без консоли**: исполняемый файл собирается как GUI-приложение
  (`WIN32` + `/ENTRY:mainCRTStartup`), лишнее консольное окно не открывается.

## Сборка и запуск (Linux)

```bash
# 1. Зависимости (Debian/Ubuntu)
sudo apt install build-essential cmake git libgl1-mesa-dev \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev

# 2. Конфигурация и сборка
#    GLFW (системный или 3.4), ImGui (docking) и SQLite скачаются автоматически.
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

# 3. Тесты хранилища (333 проверки, без UI)
ctest --test-dir build --output-on-failure

# 4. Запуск
./build/snip
```

Опционально:

```bash
# системный GLFW вместо скачивания
sudo apt install libglfw3-dev

# нативная сборка GLFW с Wayland (иначе достаточно X11/XWayland)
sudo apt install libwayland-dev libxkbcommon-dev wayland-protocols

# шрифт с кириллицей для UI (DejaVu/Liberation/Noto; ставится почти везде)
sudo apt install fonts-dejavu-core
```

Fedora:

```bash
sudo dnf install gcc-c++ cmake git mesa-libGL-devel glfw-devel \
    libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel
```

Windows (MSVC):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
.\build\Release\snip.exe
```

### Сборка без сети

Положите зависимости в `third_party/` — CMake подхватит их вместо скачивания
(для GLFW локальная копия тоже поддерживается, но проще поставить `libglfw3-dev`):

```bash
git clone --depth 1 --branch docking https://github.com/ocornut/imgui.git third_party/imgui
rm -rf third_party/imgui/.git

curl -LO https://www.sqlite.org/2024/sqlite-amalgamation-3460100.zip
unzip -j sqlite-amalgamation-3460100.zip '*/sqlite3.c' '*/sqlite3.h' -d third_party/sqlite3

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

## Структура

```
Snip/
├── CMakeLists.txt
├── README.md
├── include/              # все заголовки
│   ├── Appearance.h      # цвета, размер шрифта, загрузка шрифта
│   ├── FileSystem.h      # UTF-8 пути данных и атомарная замена файла
│   ├── Gui.h             # GuiSession: контекст ImGui, бэкенды, кадр
│   ├── LogsWindow.h      # класс окна журнала
│   ├── Platform.h        # версия GLSL и пути шрифтов
│   ├── Snippet.h         # Snippet, Bookmark, LogEntry
│   ├── SnippetStore.h    # хранилище SQLite
│   ├── Text.h            # общие trim/parseInt
│   ├── Transfer.h        # экспорт/импорт JSON
│   ├── UI.h              # класс Ui (pimpl)
│   └── Window.h          # GlfwRuntime, Window, WindowState
├── src/
│   ├── main.cpp          # композиционный корень и главный цикл
│   ├── Gui.cpp           # GuiSession: ImGui, DPI, отрисовка вьюпортов
│   ├── Window.cpp        # GlfwRuntime/Window, геометрия, события GLFW
│   ├── Platform.cpp      # GLSL и список платформенных шрифтов
│   ├── FileSystem.cpp    # UTF-8 пути данных и атомарная замена файла
│   ├── Appearance.cpp    # загрузка/сохранение/применение внешнего вида, шрифт
│   ├── LogsWindow.cpp    # окно логов: фильтр, таблица, страницы
│   ├── UI.cpp            # класс Ui: меню, закладки, поиск, блоки, диалоги
│   ├── Transfer.cpp      # JSON: писатель, минимальный парсер, экспорт/импорт
│   └── SnippetStore.cpp  # SQLite: сниппеты, теги, закладки, настройки, логи
├── tests/
│   └── store_test.cpp    # автономный тест хранилища (CTest)
└── third_party/          # опционально: imgui/, glfw/, sqlite3/
```

## Хранилище

`SnippetStore` не зависит от UI: `init(path)`, `add(..., bookmark_id)`, `update`,
`remove`, `incrementUse`, `reorderBookmark`, `linkBookmark`, `setSnippetStats`,
`runInTransaction`,
`addLog`/`countLogs`/`getLogs`, `setSetting`/`getSetting`, `getAll`, `search`,
`getBookmarks`, `addBookmark`, `renameBookmark`, `removeBookmark`,
`getBookmarkSnippets`, `close`, `lastError`.
Экспорт/импорт JSON вынесен в `src/Transfer.cpp` (namespace `transfer`,
`exportJson`/`importJson`, собственный минимальный парсер без внешних библиотек).
Все коды возврата SQLite проверяются; `add`/`update`/`remove`, перестановка, операции
с закладками и импорт JSON выполняются в транзакциях с откатом при ошибке. Схема БД соответствует ТЗ;
дополнительно созданы:

- `bookmark_snippets.position` — ручной порядок внутри конкретной закладки; список
  закладки сортируется по нему. Для старых БД колонка и позиции создаются автоматически
  при `init()`; `snippets.position` остаётся общим порядком добавления для `getAll()`
  и экспорта;
- уникальный индекс `idx_snippet_tags_pair(snippet_id, tag_id)`;
- `bookmarks(id, name UNIQUE, position)` и
  `bookmark_snippets(bookmark_id, snippet_id, position)` — закладки-коллекции
  (сниппет может быть в нескольких закладках, порядок у каждой свой);
- `settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)`: параметры окна
  (`window_x`, `window_y`, `window_width`, `window_height`, `window_maximized`;
  размеры — в логических пикселях) и внешнего вида (`ui_bg`, `ui_text`, `ui_font_size`);
- `logs(id, created_at, level, action, message, is_error)` + индекс
  `idx_logs_created(created_at DESC, id DESC)` — журнал событий для фильтрации
  (по ошибкам, действию, времени) и постраничного просмотра.

- Путь к БД задаёт `file::defaultDatabasePath()` (`src/FileSystem.cpp`):
  `$XDG_DATA_HOME/snip/snippets.db` или `~/.local/share/snip/snippets.db`
  (на Windows — `%LOCALAPPDATA%\snip\snippets.db`).
- Теги нормализуются: обрезка пробелов, без пустых и дубликатов; при удалении/замене
  тегов теги-сироты вычищаются.
- Поиск — подстрока по `title`/`body` через SQL-функцию `snip_contains` (русская
  кириллица и ASCII без учёта регистра; `%` и `_` — обычные символы).

## Примечания

- Проверки ОС (`_WIN32`, `__APPLE__`) собраны в `src/Platform.cpp` (версия GLSL и список
  шрифтов), `src/Window.cpp` (хинты GLFW и настройки macOS) и `src/FileSystem.cpp`
  (UTF-8 пути данных, атомарная замена файла). В остальном коде условной компиляции нет.
- `main.cpp` — явный композиционный корень: инициализация GLFW, открытие хранилища,
  создание окна, запуск `GuiSession`, главный цикл и сохранение состояния. Владельцы
  ресурсов — RAII-классы `GlfwRuntime`, `Window`, `GuiSession`; `Ui` и `LogsWindow`
  хранят состояние между кадрами в экземплярах, а не в статических переменных.
- Подписи интерфейса русские, поэтому при старте подключается системный TTF с
  кириллицей (DejaVu Sans, Liberation Sans, Noto Sans, Segoe UI, Arial). Если шрифт
  не найден, остаётся встроенный шрифт ImGui (кириллица в нём не отображается).
  Размер шрифта по умолчанию — 20 px (логических), дополнительно умножается на
  масштаб DPI монитора; меняется в «Настройки → Внешний вид...».
- Свои цели собираются с `-Wall -Wextra -Wpedantic` (MSVC: `/W4`), предупреждений нет.
- Тесты отключаются флагом `-DSNIP_BUILD_TESTS=OFF`.
