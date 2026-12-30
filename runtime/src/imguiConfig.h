#pragma once

// Compile-time configuration of Dear ImGui, included by imgui.h through IMGUI_USER_CONFIG.

// Wide enough to address the merged vertices of all windows, and readable in shaders without 16-bit storage.
#define ImDrawIdx unsigned int

#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#define IMGUI_DISABLE_DEMO_WINDOWS
#define IMGUI_DISABLE_DEBUG_TOOLS

// Memory comes from debugUi, and the UI must not touch the file system or start processes.
#define IMGUI_DISABLE_DEFAULT_ALLOCATORS
#define IMGUI_DISABLE_FILE_FUNCTIONS
#define IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
#define IMGUI_DISABLE_TIME_FUNCTIONS
