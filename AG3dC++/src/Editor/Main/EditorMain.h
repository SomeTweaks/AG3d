#pragma once

#include <windows.h>
#include <memory>

// Ag3dc++ renderer forward declarations (defined in Renderer.cpp .global scope).
struct Renderer;
struct DebugLineBatcher;

// ---------------------------------------------------------------------
// Editor entry point declaration.
// ---------------------------------------------------------------------
int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow);