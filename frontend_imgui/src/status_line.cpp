#include "status_line.hpp"

#include <imgui.h>

#include <cctype>
#include <cstdint>
#include <string>

#include "theme.hpp"

namespace zedit::frontend {

using zedit::core::Cursor;
using zedit::core::Editor;
using zedit::core::EditingStyle;
using zedit::core::Mode;

namespace {

size_t count_words(const std::string& text) {
  size_t count = 0;
  bool in_word = false;
  for (char c : text) {
    bool is_space = std::isspace(static_cast<unsigned char>(c)) != 0;
    if (is_space) {
      in_word = false;
    } else if (!in_word) {
      in_word = true;
      ++count;
    }
  }
  return count;
}

// Counting words means copying and scanning the whole buffer, so do it only
// when the content changes rather than every frame. PieceTable::revision()
// changes on every edit (undo/redo included) and is unique process-wide, so
// one cache entry stays correct across buffer switches too.
size_t cached_word_count(const zedit::core::PieceTable& buffer) {
  static uint64_t cached_revision = 0;
  static size_t cached_words = 0;
  if (buffer.revision() != cached_revision) {
    cached_words = count_words(buffer.to_string());
    cached_revision = buffer.revision();
  }
  return cached_words;
}

std::string position_info(const Editor& ed) {
  Cursor c = ed.cursor();
  size_t total_lines = ed.buffer().line_count();
  size_t words = cached_word_count(ed.buffer());
  // Position/line-count/word-count come before the path rather than
  // after: they're always short, so keeping them first means they stay
  // visible even when a long path runs past the window's right edge and
  // gets clipped (this window has no horizontal scrolling).
  std::string out;
  out += std::to_string(c.line + 1);
  out += ":";
  out += std::to_string(c.col + 1);
  out += "  ";
  out += std::to_string(total_lines);
  out += total_lines == 1 ? " line" : " lines";
  out += "  ";
  out += std::to_string(words);
  out += words == 1 ? " word  " : " words  ";
  if (ed.is_diff_stale()) out += "Diff (stale)  ";
  out += ed.filename().empty() ? "[No Name]" : ed.filename();
  if (ed.dirty()) out += " [+]";
  return out;
}

// Fills the strip from the cursor down to the bottom of the current window
// (inside its border) with the status_bar color, plus a rule along its top
// edge in the border color, so the status line reads as a bar rather than
// text floating on the editor background. Drawn first, so the text lands on
// top of it.
void draw_status_background() {
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  ImVec2 win_pos = ImGui::GetWindowPos();
  ImVec2 win_size = ImGui::GetWindowSize();
  float border = ImGui::GetStyle().WindowBorderSize;
  float top = ImGui::GetCursorScreenPos().y - 2.0f;
  float left = win_pos.x + border;
  float right = win_pos.x + win_size.x - border;
  float bottom = win_pos.y + win_size.y - border;
  draw_list->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), status_bar_color());
  draw_list->AddLine(ImVec2(left, top), ImVec2(right, top), border_color());
}

// Vertical padding inside a badge. Text placed beside a badge is pushed down
// by the same amount so both sit on one baseline.
constexpr float kBadgePadY = 1.0f;

// A compact rounded label. Leaves the cursor just after it so the caller can
// SameLine.
void draw_badge(const char* text, ImU32 bg) {
  const ImVec2 text_size = ImGui::CalcTextSize(text);
  const float pad_x = 6.0f;
  const float pad_y = kBadgePadY;
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const ImVec2 wh(text_size.x + pad_x * 2.0f, text_size.y + pad_y * 2.0f);
  ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + wh.x, p.y + wh.y), bg, 3.0f);
  ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + pad_x, p.y + pad_y),
                                      contrasting_text_color(bg), text);
  ImGui::Dummy(wh);
}

}  // namespace

StatusLineModel status_line_model(const Editor& ed) {
  StatusLineModel m;
  const bool vi = ed.editing_style() == EditingStyle::Vim;
  m.vi_badge = vi;

  if (ed.mode() == Mode::CommandLine || ed.mode() == Mode::Search) {
    m.input_active = true;
    m.input_prefix = ed.line_input_prefix();
    m.input = ed.command_line_buffer();
    // In gedit style these modes aren't part of the usual typing flow, but
    // if they appear, the input still takes the bar -- without a VI badge or
    // a mode badge, since gedit style shows no mode labels besides SELECTION.
    if (vi) {
      if (ed.mode() == Mode::CommandLine) {
        m.mode_label = "COMMAND";
        m.mode_color_key = "mode_command";
      } else {
        m.mode_label = "SEARCH";
        m.mode_color_key = "mode_search";
      }
    }
    return m;
  }

  m.info = position_info(ed);

  if (vi) {
    switch (ed.mode()) {
      case Mode::Insert:
        m.mode_label = "INSERT";
        m.mode_color_key = "mode_insert";
        break;
      case Mode::Visual:
        m.mode_label = "VISUAL";
        m.mode_color_key = "mode_visual";
        break;
      case Mode::VisualLine:
        m.mode_label = "VISUAL LINE";
        m.mode_color_key = "mode_visual_line";
        break;
      default:
        m.mode_label = "NORMAL";
        m.mode_color_key = "mode_normal";
        break;
    }
  } else if (ed.mode() == Mode::Visual || ed.mode() == Mode::VisualLine) {
    // Gedit style has no vim modes to report -- a permanent "INSERT" would
    // just be noise for someone who chose gedit style specifically to not
    // think about modes. A "SELECTION" badge during an active selection is
    // still worth showing, since text visibly highlighting without an
    // obvious cause is more confusing than a state label would be.
    m.mode_label = "SELECTION";
    m.mode_color_key = "mode_selection";
  }
  return m;
}

void render_status_line(const Editor& ed) {
  draw_status_background();
  const StatusLineModel m = status_line_model(ed);

  bool any_badge = false;
  if (m.vi_badge) {
    draw_badge("VI", theme_color("vi_badge"));
    any_badge = true;
  }
  if (!m.mode_label.empty()) {
    if (any_badge) ImGui::SameLine(0.0f, 6.0f);
    draw_badge(m.mode_label.c_str(), theme_color(m.mode_color_key));
    any_badge = true;
  }

  if (any_badge) {
    // SameLine returns to the top of the badge row; drop by the badge's
    // padding so this text shares the badge label's baseline.
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + kBadgePadY);
  }
  if (m.input_active) {
    ImGui::Text("%c%s", m.input_prefix, m.input.c_str());
  } else {
    // On the bar itself, first: it is one row high, so a second row would be
    // drawn below the window's edge.
    if (!ed.last_error().empty()) {
      ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "%s", ed.last_error().c_str());
      ImGui::SameLine(0.0f, 16.0f);
    }
    ImGui::TextUnformatted(m.info.c_str());
  }
}

}  // namespace zedit::frontend
