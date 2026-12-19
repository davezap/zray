
#define _CRT_SECURE_NO_WARNINGS
#define SDL_MAIN_USE_CALLBACKS 1  /* use the callbacks instead of main() */

#include <SDL3/SDL.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_main.h>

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
}

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[])
{
	SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");	// one click both focuses the window and captures
	SDL_Init(SDL_INIT_VIDEO);
	window = SDL_CreateWindow(Z_WINDOW_TITLE, SCREEN_WIDTH, SCREEN_HEIGHT, 0);
	renderer = SDL_CreateRenderer(window, NULL);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
	g_pixels = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRX32, SDL_TEXTUREACCESS_STREAMING, SCREEN_WIDTH, SCREEN_HEIGHT);

    t1 = SDL_GetTicks();

    if (argc > 1) g_world_file = argv[1];	// a world file to start in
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
            capture_mouse(true);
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



