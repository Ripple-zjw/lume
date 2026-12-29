#pragma once
class LauncherWindow;
class Renderer;
struct AppOptions;
void ApplyStartupActions(const AppOptions& options, LauncherWindow& window, Renderer& renderer);
