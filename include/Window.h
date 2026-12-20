// snip — окно приложения и сохранение его геометрии в БД.

#pragma once

#include "SnippetStore.h"

struct GLFWwindow;

struct WindowState {
    int x = 0;
    int y = 0;
    int width = 0;   // физические пиксели для glfwCreateWindow
    int height = 0;
    bool has_pos = false;
    bool maximized = false;
};

// Читает сохранённую геометрию (логические px) и переводит в физические под текущий DPI.
WindowState loadWindowState(SnippetStore& store);

// Выставляет хинты, создаёт окно, восстанавливает позицию/размер/развёрнутость,
// делает контекст текущим и включает VSync. Возвращает nullptr при ошибке.
GLFWwindow* createAppWindow(const WindowState& state);

// Масштаб содержимого окна (DPI/96), 1.0 при неизвестном значении.
float windowContentScale(GLFWwindow* window);

// Сохраняет геометрию окна в settings и пишет запись в журнал.
void saveWindowState(SnippetStore& store, GLFWwindow* window);
