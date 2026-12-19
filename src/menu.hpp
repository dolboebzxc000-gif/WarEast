#pragma once

// v14: CleverLite-style menu (adapted from SRC-BASE\menus-imgui\projects\cleverlitemenu).
// Fixed 720x500 dark/green overlay drawn with ImDrawList; opened with Insert.
namespace we {
namespace menu {

void ApplyStyle();
void Render(int screenW, int screenH, bool visible);

} // namespace menu
} // namespace we
