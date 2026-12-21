
#define _CRT_SECURE_NO_WARNINGS
#define SDL_MAIN_USE_CALLBACKS 1  /* use the callbacks instead of main() */

#include <SDL3/SDL.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_main.h>

#include <filesystem>

#include "config.h"
#include "engine.h"
#include "z_helpers.h"


SDL_Window* window = NULL;
SDL_Renderer* renderer = NULL;
uint64_t t1 = 0;
SDL_Texture* g_pixels = 0;

// Captured = pointer hidden and held in the window, so movement turns the camera without hitting an edge.
static void capture_mouse(bool on)
{
    if (on == g_mouse_captured) return;
    if (!SDL_SetWindowRelativeMouseMode(window, on) && on) return;
    g_mouse_captured = on;
    g_mouse_dx = g_mouse_dy = 0;
    if (!on) g_mouse_left = g_mouse_click = false;
}

// zray reads world.json and textures/ from the folder it runs in. Double-click the program and that's its own folder,
// x64\Release, so look there and then in each folder above it.
static bool find_world_folder()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists("world.json", ec)) return true;
    const char* base = SDL_GetBasePath();
    if (!base) return false;
    fs::path dir = fs::path(reinterpret_cast<const char8_t*>(base)).parent_path();	// SDL's paths are UTF-8
    for (;; dir = dir.parent_path()) {
        if (fs::exists(dir / "world.json", ec)) { fs::current_path(dir, ec); return !ec; }
        if (dir == dir.parent_path()) return false;
    }
}

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[])
{
	SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");	// one click both focuses the window and captures
	SDL_Init(SDL_INIT_VIDEO);
	if (argc > 1) {	// a world file to start in, found before the folder changes
		std::error_code ec;
		g_world_file = std::filesystem::absolute(argv[1], ec).string();
	}
	if (!find_world_folder()) {
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, Z_WINDOW_TITLE, "Can't find world.json. Keep the program somewhere inside the zray folder, or start it from there.", NULL);
		return SDL_APP_FAILURE;
	}
	window = SDL_CreateWindow(Z_WINDOW_TITLE, SCREEN_WIDTH, SCREEN_HEIGHT, 0);
	renderer = SDL_CreateRenderer(window, NULL);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	g_pixels = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRX32, SDL_TEXTUREACCESS_STREAMING, SCREEN_WIDTH, SCREEN_HEIGHT);
	// Full screen (Alt+Enter) only stretches the picture: zray still draws SCREEN_WIDTH x SCREEN_HEIGHT, and the graphics
	// card scales it up, smoothly, keeping its shape (black bars if the screen's is different).
	SDL_SetTextureScaleMode(g_pixels, SDL_SCALEMODE_LINEAR);
	SDL_SetRenderLogicalPresentation(renderer, SCREEN_WIDTH, SCREEN_HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    t1 = SDL_GetTicks();

    init_world();

    return SDL_APP_CONTINUE;  /* carry on with the program! */
}

/* This function runs once at shutdown. */
void SDL_AppQuit(void* appstate, SDL_AppResult result)
{
    deinit_world();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    /* SDL will clean up the window/renderer for us. */
}



SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event)
{
    switch (event->type) {
        case SDL_EVENT_QUIT:
            return SDL_APP_SUCCESS;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event->button.button == SDL_BUTTON_LEFT && g_mouse_captured) g_mouse_left = g_mouse_click = true;		// the click that captures it doesn't grab
            capture_mouse(true);
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event->button.button == SDL_BUTTON_LEFT) g_mouse_left = false;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            capture_mouse(false);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (g_mouse_captured) {
                g_mouse_dx += event->motion.xrel;
                g_mouse_dy += event->motion.yrel;
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (event->key.scancode == SDL_SCANCODE_ESCAPE) capture_mouse(false);
            if ((event->key.scancode == SDL_SCANCODE_RETURN || event->key.scancode == SDL_SCANCODE_KP_ENTER) && (event->key.mod & SDL_KMOD_ALT) && !event->key.repeat) {
                SDL_SetWindowFullscreen(window, !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));	// the desktop's own size, not a change of mode
                break;
            }
            handle_key_event_down(event->key.scancode);
            break;
        case SDL_EVENT_KEY_UP:
            handle_key_event_up(event->key.scancode);
            break;
    }
    return SDL_APP_CONTINUE;
}


SDL_AppResult SDL_AppIterate(void* appstate)
{
    uint64_t t2 = SDL_GetTicks();
    float delta = static_cast<float>(t2 - t1);

    void* data;
    int pitch;
    if (delta > SCREEN_TICKS_PER_FRAME) {
        t1 = t2;
        bool ok = SDL_LockTexture(g_pixels, NULL, &data, &pitch);
        {
            #ifdef Z_BLANK_FRAME
                SDL_memset4(data, 0, SCREEN_WIDTH * SCREEN_HEIGHT);
            #endif

            main_loop(static_cast<ScreenPixel*>(data));
            

        }
        SDL_UnlockTexture(g_pixels);

        // copy to window
        SDL_RenderTexture(renderer, g_pixels, NULL, NULL);

        render_text_overlay(renderer);

        SDL_RenderPresent(renderer);
    }
    else {
        // Nothing to do until the next frame is due. Sleep, because the render threads want this core.
        SDL_Delay(static_cast<Uint32>(SCREEN_TICKS_PER_FRAME + 1 - delta));
    }
    return SDL_APP_CONTINUE;  /* carry on with the program! */
}



