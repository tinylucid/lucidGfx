#include "runtime/src/uiWidgets.h"

#include <glm/common.hpp>
#include <glm/gtc/color_space.hpp>
#include <glm/vec3.hpp>
#include <imgui_internal.h>


static constexpr f32 LabelShare = 0.35f; // Part of a row that the label takes.

bool uiBeginPanel(const char *pTitle)
{
    ImGui::BeginChild(pTitle, ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const u32 transparent = IM_COL32(0x00, 0x00, 0x00, 0x00);
    ImGui::PushStyleColor(ImGuiCol_Header, transparent);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, transparent);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, transparent);
    ImGui::PushStyleVarX(ImGuiStyleVar_FramePadding, ImGui::GetStyle().FramePadding.x * 0.25f);
    const bool isOpen = ImGui::CollapsingHeader(pTitle, ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    return isOpen;
}

void uiEndPanel()
{
    ImGui::EndChild();
}

void uiBeginRow(const char *pLabel)
{
    const f32 rowWidth = ImGui::GetContentRegionAvail().x;
    const f32 startX = ImGui::GetCursorPosX();
    const f32 labelWidth = rowWidth * LabelShare;
    ImGui::AlignTextToFramePadding();
    ImGui::SetCursorPosX(startX + glm::max(labelWidth - ImGui::CalcTextSize(pLabel).x, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, UiDimTextColor);
    ImGui::TextUnformatted(pLabel);
    ImGui::PopStyleColor();
    ImGui::SameLine(startX + labelWidth + ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

bool uiCombo(const char *pLabel, const char *pTooltip, const char *const *ppNames, u32 nameCount, u32 *pIndex)
{
    bool hasChanged = false;
    uiBeginRow(pLabel);
    ImGui::PushID(pLabel);
    if (ImGui::BeginCombo("##combo", ppNames[*pIndex]))
    {
        for (u32 i = 0u; i < nameCount; i += 1u)
        {
            if (ImGui::Selectable(ppNames[i], i == *pIndex))
            {
                hasChanged = i != *pIndex;
                *pIndex = i;
            }
        }
        ImGui::EndCombo();
    }
    else
    {
        ImGui::SetItemTooltip("%s", pTooltip);
    }
    ImGui::PopID();
    return hasChanged;
}

bool uiSlider(const char *pLabel, const char *pTooltip, const char *pFormat, f32 min, f32 max, f32 *pValue)
{
    uiBeginRow(pLabel);
    ImGui::PushID(pLabel);
    const bool hasChanged = ImGui::SliderFloat("##slider", pValue, min, max, pFormat,
                                               ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    if (!ImGui::IsItemActive())
    {
        ImGui::SetItemTooltip("%s", pTooltip);
    }
    ImGui::PopID();
    return hasChanged;
}

bool uiCheckbox(const char *pLabel, const char *pTooltip, const char *pText, bool *pValue)
{
    uiBeginRow(pLabel);
    ImGui::PushID(pLabel);
    const bool hasChanged = ImGui::Checkbox(pText, pValue);
    ImGui::SetItemTooltip("%s", pTooltip);
    ImGui::PopID();
    return hasChanged;
}

void uiProgress(const char *pLabel, const char *pTooltip, const char *pText, f32 fraction)
{
    uiBeginRow(pLabel);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight());
    const ImVec2 max(min.x + size.x, min.y + size.y);
    uiDrawBar(min, max, fraction, UiTrackColor, UiAccentColor);
    uiDrawBarText(min, max, pText, "");
    ImGui::Dummy(size);
    ImGui::SetItemTooltip("%s", pTooltip);
}

void uiSwatch(u32 color)
{
    const f32 size = ImGui::GetFontSize();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x, min.y + (size * 0.15f)),
                                              ImVec2(min.x + (size * 0.7f), min.y + (size * 0.85f)), color,
                                              size * 0.15f);
    ImGui::Dummy(ImVec2(size * 0.7f, size));
}

u32 uiToSrgb(u32 linearColor)
{
    const ImVec4 linear = ImGui::ColorConvertU32ToFloat4(linearColor);
    const glm::vec3 color = glm::convertLinearToSRGB(glm::vec3(linear.x, linear.y, linear.z));
    return ImGui::ColorConvertFloat4ToU32(ImVec4(color.x, color.y, color.z, 1.0f));
}

// Clipping the fill instead of shortening it keeps its left corners round at any value.
void uiDrawBar(ImVec2 min, ImVec2 max, f32 fraction, u32 trackColor, u32 fillColor)
{
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    const f32 rounding = ImGui::GetStyle().FrameRounding;
    pDrawList->AddRectFilled(min, max, trackColor, rounding);
    if (fraction > 0.0f)
    {
        const f32 fillWidth = (max.x - min.x) * glm::min(fraction, 1.0f);
        pDrawList->PushClipRect(min, ImVec2(min.x + fillWidth, max.y), true);
        pDrawList->AddRectFilled(min, max, fillColor, rounding);
        pDrawList->PopClipRect();
    }
}

void uiDrawBarText(ImVec2 min, ImVec2 max, const char *pLeftText, const char *pRightText)
{
    ImDrawList *pDrawList = ImGui::GetWindowDrawList();
    const u32 color = ImGui::GetColorU32(ImGuiCol_Text);
    const f32 padding = ImGui::GetStyle().FramePadding.x;
    const f32 textY = min.y + (((max.y - min.y) - ImGui::GetFontSize()) * 0.5f);
    pDrawList->AddText(ImVec2(min.x + padding, textY), color, pLeftText);
    pDrawList->AddText(ImVec2(max.x - padding - ImGui::CalcTextSize(pRightText).x, textY), color, pRightText);
}

// Keeps the text equally long from 1 to 99 ms.
void uiFormatMillis(char *pOutText, usize capacity, f64 timeMs)
{
    ImFormatString(pOutText, capacity, (timeMs < 10.0) ? "%.2f ms" : "%.1f ms", timeMs);
}

void uiFormatCount(char *pOutText, usize capacity, u64 count)
{
    const f64 value = static_cast<f64>(count);
    if (count >= 1000000u)
    {
        ImFormatString(pOutText, capacity, "%.2f M", value / 1000000.0);
    }
    else if (count >= 1000u)
    {
        ImFormatString(pOutText, capacity, "%.1f K", value / 1000.0);
    }
    else
    {
        ImFormatString(pOutText, capacity, "%llu", static_cast<unsigned long long>(count));
    }
}
