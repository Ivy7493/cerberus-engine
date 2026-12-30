#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <string>

namespace eng::editor {

// Undo and redo for anything: a step knows how to take itself back and do
// itself again. Past `maxBytes` the oldest steps are forgotten (never the
// newest). A step must not touch the history it's in.
class History {
public:
    struct Step {
        std::string label;  // "Raise"
        std::function<void()> undo, redo;
        size_t bytes = 0;   // roughly what the two hold on to
    };

    explicit History(size_t maxBytes = size_t(64) << 20) : m_maxBytes(maxBytes) {}
    void push(Step step);  // for something already done; whatever was undone is gone
    void clear();
    // The step undone or redone; null = nothing left.
    const Step* undo();
    const Step* redo();
    bool canUndo() const { return m_done > 0; }
    bool canRedo() const { return m_done < m_steps.size(); }
    size_t bytes() const { return m_bytes; }

private:
    std::deque<Step> m_steps;
    size_t m_done = 0;  // how many of them are applied
    size_t m_bytes = 0, m_maxBytes;
};

}  // namespace eng::editor
