// snip — внутренние помощники SnippetStore, общие для core/CRUD/bricks.

#pragma once

#include "SnippetStore.h"
#include "Text.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace store_detail {

// RAII-обёртка над sqlite3_stmt: сама проверяет привязку параметров и финализируется.
struct Stmt {
    sqlite3_stmt* s = nullptr;
    bool ok = true;

    Stmt(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK) {
            s = nullptr;
        }
        ok = s != nullptr;
    }
    ~Stmt() { sqlite3_finalize(s); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    Stmt& bind(int i, const std::string& v) {
        ok = ok && sqlite3_bind_text(s, i, v.c_str(), static_cast<int>(v.size()),
                                     SQLITE_TRANSIENT) == SQLITE_OK;
        return *this;
    }
    Stmt& bind(int i, sqlite3_int64 v) {
        ok = ok && sqlite3_bind_int64(s, i, v) == SQLITE_OK;
        return *this;
    }
    Stmt& bindNull(int i) {
        ok = ok && sqlite3_bind_null(s, i) == SQLITE_OK;
        return *this;
    }
    Stmt& reset() {
        sqlite3_reset(s);
        sqlite3_clear_bindings(s);
        ok = true;
        return *this;
    }
    int step() { return sqlite3_step(s); }
    explicit operator bool() const { return s != nullptr; }
};

// Чтение TEXT-колонки в std::string.
inline std::string text(sqlite3_stmt* stmt, int column) {
    const auto* ptr = reinterpret_cast<const char*>(sqlite3_column_text(stmt, column));
    const int bytes = sqlite3_column_bytes(stmt, column);
    return ptr != nullptr && bytes > 0
               ? std::string(ptr, static_cast<std::size_t>(bytes))
               : std::string();
}

// Нормализация тегов: trim, без пустых и дубликатов, порядок сохраняется.
inline std::vector<std::string> normalizeTags(const std::vector<std::string>& tags) {
    std::vector<std::string> out;
    for (const std::string& raw : tags) {
        std::string tag = strutil::trim(raw);
        if (!tag.empty() && std::find(out.begin(), out.end(), tag) == out.end()) {
            out.push_back(std::move(tag));
        }
    }
    return out;
}

// Нижний регистр для ASCII и кириллицы (UTF-8); остальные символы не меняются.
inline std::string utf8Lower(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const auto c = static_cast<unsigned char>(in[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
            ++i;
        } else if (c == 0xD0 && i + 1 < in.size() &&
                   ((static_cast<unsigned char>(in[i + 1]) >= 0x90 &&
                     static_cast<unsigned char>(in[i + 1]) <= 0x9F) ||
                    (static_cast<unsigned char>(in[i + 1]) >= 0xA0 &&
                     static_cast<unsigned char>(in[i + 1]) <= 0xAF))) {
            const auto next = static_cast<unsigned char>(in[i + 1]);
            // А-П: 0xD0 0x90..0x9F -> 0xD0 0xB0..0xBF; Р-Я: 0xD0 0xA0..0xAF -> 0xD1 0x80..0x8F.
            out.push_back(static_cast<char>(next <= 0x9F ? 0xD0 : 0xD1));
            out.push_back(static_cast<char>(next <= 0x9F ? next + 0x20 : next - 0x20));
            i += 2;
        } else if (c == 0xD0 && i + 1 < in.size() &&
                   static_cast<unsigned char>(in[i + 1]) == 0x81) {
            out += "\xD1\x91"; // Ё -> ё
            i += 2;
        } else {
            out.push_back(static_cast<char>(c));
            ++i;
        }
    }
    return out;
}

// SQL-функция snip_contains(haystack, needle): регистронезависимый поиск подстроки.
inline void sqlContains(sqlite3_context* ctx, int argc, sqlite3_value** argv) {
    if (argc != 2 || sqlite3_value_type(argv[0]) == SQLITE_NULL ||
        sqlite3_value_type(argv[1]) == SQLITE_NULL) {
        sqlite3_result_int(ctx, 0);
        return;
    }
    const auto* h = sqlite3_value_text(argv[0]);
    const int hb = sqlite3_value_bytes(argv[0]);
    const auto* n = sqlite3_value_text(argv[1]);
    const int nb = sqlite3_value_bytes(argv[1]);
    if (h == nullptr || n == nullptr) {
        sqlite3_result_int(ctx, 0);
        return;
    }
    const std::string hay = utf8Lower(std::string_view(reinterpret_cast<const char*>(h), static_cast<std::size_t>(hb)));
    const std::string needle = utf8Lower(std::string_view(reinterpret_cast<const char*>(n), static_cast<std::size_t>(nb)));
    sqlite3_result_int(ctx, hay.find(needle) != std::string::npos ? 1 : 0);
}


inline bool validGeometry(const BrickGeometry& g) {
    return g.x >= 0 && g.y >= 0 &&
           g.width >= kBrickMinWidth && g.height >= kBrickMinHeight &&
           g.width <= kBrickMaxSize && g.height <= kBrickMaxSize &&
           g.x <= kBrickMaxCoordinate - g.width &&
           g.y <= kBrickMaxCoordinate - g.height;
}

inline bool validStyle(const BrickStyle& style) {
    return style.corner_radius >= 0 && style.corner_radius <= kBrickMaxRadius;
}

inline bool validSnippetText(const std::string& title, const std::string& body) {
    return strutil::utf8Length(title) <= strutil::kMaxSnippetTitleLength &&
           strutil::utf8Length(body) <= strutil::kMaxSnippetBodyLength;
}

inline bool validBrickComment(const std::string& comment) {
    return strutil::utf8Length(comment) <= strutil::kMaxBrickCommentLength;
}

inline bool validCommandSeparator(const std::string& separator) {
    if (separator.empty() || separator.size() > 64) {
        return false;
    }
    for (const char c : separator) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte < 0x20u && c != '\t' && c != '\n' && c != '\r') {
            return false;
        }
        if (byte == 0x7Fu) {
            return false;
        }
    }
    return true;
}

inline bool overlaps(const BrickGeometry& a, const BrickGeometry& b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

inline Brick readBrick(sqlite3_stmt* row, int offset = 0) {
    Brick brick;
    brick.id = sqlite3_column_int(row, offset);
    brick.bookmark_id = sqlite3_column_int(row, offset + 1);
    brick.snippet_id = sqlite3_column_int(row, offset + 2);
    brick.parent_id = sqlite3_column_int(row, offset + 3);
    brick.position = sqlite3_column_int(row, offset + 4);
    brick.geometry = {sqlite3_column_int(row, offset + 5), sqlite3_column_int(row, offset + 6),
                      sqlite3_column_int(row, offset + 7), sqlite3_column_int(row, offset + 8)};
    brick.style.color = static_cast<std::uint32_t>(sqlite3_column_int64(row, offset + 9));
    brick.style.corner_radius = sqlite3_column_int(row, offset + 10);
    brick.style.comment = text(row, offset + 11);
    brick.deleted_at = sqlite3_column_int64(row, offset + 12);
    brick.command_separator = text(row, offset + 13);
    return brick;
}

inline Snippet readSnippetRow(sqlite3_stmt* row, int offset = 0) {
    Snippet snippet;
    snippet.id = sqlite3_column_int(row, offset);
    snippet.title = text(row, offset + 1);
    snippet.body = text(row, offset + 2);
    snippet.created_at = sqlite3_column_int64(row, offset + 3);
    snippet.last_used = sqlite3_column_type(row, offset + 4) == SQLITE_NULL
                           ? 0
                           : sqlite3_column_int64(row, offset + 4);
    snippet.use_count = sqlite3_column_int(row, offset + 5);
    return snippet;
}

inline std::vector<Brick> buildForest(std::vector<Brick> flat, bool orphanAsRoot) {
    std::unordered_set<int> known;
    for (const Brick& brick : flat) {
        known.insert(brick.id);
    }
    std::unordered_map<int, std::vector<Brick>> children;
    std::vector<Brick> roots;
    for (Brick& brick : flat) {
        if (brick.parent_id == 0 || (orphanAsRoot && known.count(brick.parent_id) == 0)) {
            roots.push_back(std::move(brick));
        } else if (known.count(brick.parent_id) != 0) {
            children[brick.parent_id].push_back(std::move(brick));
        }
    }
    auto attach = [&](auto&& self, Brick& brick) -> void {
        auto found = children.find(brick.id);
        if (found == children.end()) {
            return;
        }
        for (Brick& child : found->second) {
            self(self, child);
            brick.children.push_back(std::move(child));
        }
    };
    for (Brick& root : roots) {
        attach(attach, root);
    }
    return roots;
}

} // namespace store_detail
