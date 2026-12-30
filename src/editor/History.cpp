#include "eng/editor/History.h"

#include <utility>

namespace eng::editor {

void History::push(Step step) {
    while (m_steps.size() > m_done) {
        m_bytes -= m_steps.back().bytes;
        m_steps.pop_back();
    }
    m_bytes += step.bytes;
    m_steps.push_back(std::move(step));
    ++m_done;
    while (m_bytes > m_maxBytes && m_steps.size() > 1) {
        m_bytes -= m_steps.front().bytes;
        m_steps.pop_front();
        --m_done;
    }
}

void History::clear() {
    m_steps.clear();
    m_done = m_bytes = 0;
}

const History::Step* History::undo() {
    if (!canUndo()) return nullptr;
    const Step& s = m_steps[--m_done];
    s.undo();
    return &s;
}

const History::Step* History::redo() {
    if (!canRedo()) return nullptr;
    const Step& s = m_steps[m_done++];
    s.redo();
    return &s;
}

}  // namespace eng::editor
