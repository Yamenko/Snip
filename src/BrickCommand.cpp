// snip — сборка итоговой команды из корневого кирпича и его потомков.

#include "BrickCommand.h"

namespace {

void appendGroupCommand(const Snippet& snippet, const std::string& separator, std::string& out,
                        std::vector<int>& ids) {
    if (!out.empty()) {
        out += separator;
    }
    for (std::size_t i = 0; i < snippet.body.size(); ++i) {
        const char c = snippet.body[i];
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < snippet.body.size() && snippet.body[i + 1] == '\n') {
                ++i;
            }
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    ids.push_back(snippet.id);
}

void collectBrickCommands(const Brick& brick, const std::string& separator, std::string& out,
                          std::vector<int>& ids) {
    if (brick.snippet.has_value()) {
        appendGroupCommand(*brick.snippet, separator, out, ids);
    }
    for (const Brick& child : brick.children) {
        collectBrickCommands(child, separator, out, ids);
    }
}

} // namespace

std::string composeBrickCommand(const Brick& root, std::vector<int>& used_snippet_ids) {
    if (root.children.empty()) {
        if (!root.snippet.has_value()) {
            return {};
        }
        used_snippet_ids.push_back(root.snippet->id);
        return root.snippet->body;
    }
    const std::string separator =
        root.command_separator.empty() ? std::string(" ") : root.command_separator;
    std::string command;
    collectBrickCommands(root, separator, command, used_snippet_ids);
    return command;
}
