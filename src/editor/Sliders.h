#pragma once

#include "eng/map/Items.h"
#include "eng/ui/Ui.h"

#include <algorithm>

namespace eng::editor {

// A slider with its name above it, on a value in thousandths. One past the
// slider's ends is fine in a file, and mustn't be pulled in just by being shown.
inline bool slider(Clay_ElementId id, const char* label, int& thousandth, float lo, float hi, const char* format) {
    float v = map::thousandths(thousandth);
    ui::text(label, {.small = true});
    if (!ui::sliderFloat(id, "", v, std::min(lo, v), std::max(hi, v), format)) return false;
    thousandth = map::toThousandths(v);
    return true;
}

// Looks for a button that's one of several to pick from.
inline ui::ButtonOptions choice(const ui::Context& ui, bool on, float width) {
    ui::ButtonOptions o{.width = width, .small = true};
    if (on) o.color = ui.theme.accent, o.textColor = {0.08f, 0.06f, 0.04f, 1.0f};
    return o;
}

}  // namespace eng::editor
