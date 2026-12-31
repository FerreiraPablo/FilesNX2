#pragma once
#include "core.h"
#include "render.h"
#include "theme.h"

// Namespace mirrors the directory: ui/browser/.
namespace fx::ui::browser {

// File-type icon resolution shared by pane items and the drag ghost.
// Folder-like icons are grayscale -> accent tinted (cached per accent);
// every other icon (including the generic app icon) keeps original colors.
TexPtr fileIconTex(Renderer& rend, const Entry& e, const Color& accent);
// Draws the icon contain-fit in (maxW x maxH) centered at (cx, cy),
// pre-scaling into a cached 1:1 blit texture when alphaMul is opaque.
void drawFileIconFit(Renderer& rend, TexPtr t, float cx, float cy, float maxW, float maxH, float alphaMul = 1.0f);

} // namespace fx::ui::browser
