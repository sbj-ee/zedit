#include "dialog.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include <imgui.h>

namespace zedit::frontend {

float dialog_button_width(const char* label) {
  const float text = ImGui::CalcTextSize(label ? label : "").x;
  return text + ImGui::GetStyle().FramePadding.x * 2.0f;
}

float dialog_button_shared_width(const char* const* labels, int count) {
  float width = 0.0f;
  for (int i = 0; i < count; ++i) {
    width = std::max(width, dialog_button_width(labels[i]));
  }
  return width;
}

float dialog_button_row_width(int count, float button_width) {
  if (count <= 0) {
    return 0.0f;
  }
  return button_width * static_cast<float>(count) +
         ImGui::GetStyle().ItemSpacing.x * static_cast<float>(count - 1);
}

void ensure_dialog_min_width(float content_width) {
  // A zero-height Dummy pushes CursorMaxPos.x so AlwaysAutoResize picks
  // up the width even when the visible widgets (wrapped text, a shorter
  // first line) would otherwise measure narrower than the button row.
  if (content_width > 0.0f) {
    ImGui::Dummy(ImVec2(content_width, 0.0f));
  }
}

void prepare_dialog_min_width(const char* popup_name, float content_width) {
  if (!ImGui::IsPopupOpen(popup_name) || content_width <= 0.0f) {
    return;
  }
  const float min_w = content_width + ImGui::GetStyle().WindowPadding.x * 2.0f;
  ImGui::SetNextWindowSizeConstraints(ImVec2(min_w, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
}

bool dialog_button(const char* label, float width) {
  // Never pass a width narrower than the label, even if the caller
  // computed a shared width under a different font or style.
  const float w = std::max(width, dialog_button_width(label));
  return ImGui::Button(label, ImVec2(w, 0.0f));
}

}  // namespace zedit::frontend
