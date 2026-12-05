#pragma once

#include <initializer_list>

namespace zedit::frontend {

// Width of a button that fully contains `label`: the text width plus
// FramePadding on both sides. Using this (or a shared max of it) instead
// of a hard-coded pixel width is what keeps "Discard All & Quit" and
// similar labels from clipping when the font is large.
float dialog_button_width(const char* label);

// The max of dialog_button_width over `labels`, so a row of buttons is
// consistent when they all fit.
float dialog_button_shared_width(const char* const* labels, int count);
inline float dialog_button_shared_width(std::initializer_list<const char*> labels) {
  return dialog_button_shared_width(labels.begin(), static_cast<int>(labels.size()));
}

// Width of a row of `count` buttons each `button_width` wide, including
// ItemSpacing between them.
float dialog_button_row_width(int count, float button_width);

// Makes the current window at least `content_width` wide (plus window
// padding is applied by ImGui itself). Call inside a BeginPopupModal
// so AlwaysAutoResize cannot shrink below the button row or the message.
void ensure_dialog_min_width(float content_width);

// If this popup is already open, constrain its next Begin to be at least
// `content_width` plus window padding. Call immediately before
// BeginPopupModal so the constraint cannot leak onto some other window
// (SetNextWindowSizeConstraints is consumed by the next Begin).
void prepare_dialog_min_width(const char* popup_name, float content_width);

// A button sized to `width` (typically a shared width) and default height.
bool dialog_button(const char* label, float width);

}  // namespace zedit::frontend
