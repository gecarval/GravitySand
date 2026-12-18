#include "App.hpp"
#include "Window.hpp"

constexpr char windowTitle[] = "Gravity Sand";
constexpr int  windowWidth = 1280;
constexpr int  windowHeight = 720;
constexpr int  minWindowWidth = 800;
constexpr int  minWindowHeight = 450;

int main(void) {
	// Declared before App so the window outlives the GPU resources in it.
	raylib::Window window(windowWidth, windowHeight, windowTitle,
						  FLAG_WINDOW_RESIZABLE);
	SetWindowMinSize(minWindowWidth, minWindowHeight);
	App app(window);
	app.run();
	return (0);
}
