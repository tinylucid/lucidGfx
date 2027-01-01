#pragma once

#include "shared/baseTypes.h"

#include <imgui.h>


// Widgets and colors shared by the modules of the debug UI. Not for other modules, as this exposes ImGui.

// Modeled on Blender's dark theme, with darker backgrounds and more contrast between them.
constexpr u32 UiWindowColor = IM_COL32(0x1E, 0x1E, 0x1E, 0xFF);
constexpr u32 UiPanelColor = IM_COL32(0x2F, 0x2F, 0x2F, 0xFF);
constexpr u32 UiTrackColor = IM_COL32(0x15, 0x15, 0x15, 0xFF);
constexpr u32 UiFieldColor = IM_COL32(0x50, 0x50, 0x50, 0xFF);
constexpr u32 UiFieldHoveredColor = IM_COL32(0x60, 0x60, 0x60, 0xFF);
constexpr u32 UiAccentColor = IM_COL32(0x47, 0x78, 0xC4, 0xFF);
constexpr u32 UiAccentHoveredColor = IM_COL32(0x57, 0x8A, 0xD8, 0xFF);
constexpr u32 UiBudgetLineColor = IM_COL32(0xB0, 0x45, 0x40, 0xFF);
constexpr u32 UiGraphLineColor = IM_COL32(0x7F, 0xA9, 0xE6, 0xFF);
constexpr u32 UiTextColor = IM_COL32(0xF0, 0xF0, 0xF0, 0xFF);
constexpr u32 UiDimTextColor = IM_COL32(0xAA, 0xAA, 0xAA, 0xFF);
constexpr u32 UiMarkerColor = IM_COL32(0xFF, 0xD0, 0x50, 0xFF); // In the scene and on maps.
constexpr u32 UiGoodColor = IM_COL32(0x70, 0xD0, 0x70, 0xFF);
constexpr u32 UiBadColor = IM_COL32(0xF0, 0x60, 0x50, 0xFF);

// A rounded box with a foldable title. Returns whether it is unfolded; call uiEndPanel in both cases.
[[nodiscard]] bool uiBeginPanel(const char *pTitle);
void uiEndPanel();
// Puts the label in the left column, aligned to the value that follows in the right one.
void uiBeginRow(const char *pLabel);
// Returns true if the user has chosen something.
bool uiCombo(const char *pLabel, const char *pTooltip, const char *const *ppNames, u32 nameCount, u32 *pIndex);
bool uiSlider(const char *pLabel, const char *pTooltip, const char *pFormat, f32 min, f32 max, f32 *pValue);
bool uiCheckbox(const char *pLabel, const char *pTooltip, const char *pText, bool *pValue);
void uiDrawBar(ImVec2 min, ImVec2 max, f32 fraction, u32 trackColor, u32 fillColor);
void uiDrawBarText(ImVec2 min, ImVec2 max, const char *pLeftText, const char *pRightText);
// A row with a bar instead of a field.
void uiProgress(const char *pLabel, const char *pTooltip, const char *pText, f32 fraction);
// A small filled square in the height of a line of text.
void uiSwatch(u32 color);
// Converts the packed linear colors of gpuAbi.h to those of ImGui.
[[nodiscard]] u32 uiToSrgb(u32 linearColor);
void uiFormatMillis(char *pOutText, usize capacity, f64 timeMs);
void uiFormatCount(char *pOutText, usize capacity, u64 count);
