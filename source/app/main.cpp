#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include "app.h"
#include "ftp_client.h"
#include <cstdio>
#include <sys/stat.h>

#ifdef __SWITCH__
#include <switch.h>
// Concurrent FS from main + worker threads (bootLog, settings, textures)
// needs more than libnx's single default fs session.
u32 __nx_fs_num_sessions = 8;
// Exit mode read by libnx at process exit: 0 = return through the resident
// hbloader (back to the homebrew menu / default load), 1 = pop straight to
// HOME. Strong C definition overrides libounce's weak BSS default (Sphaira
// pattern); quit and .nro launch both set it to 0 explicitly before exiting
// (see ui/sheets/sheet_core.cpp act 9200 and nroLaunch in formats/formats_nro.cpp).
extern "C" u32 __nx_applet_exit_mode = 0;

// Horizon services come up before main() (libnx calls these from its own
// startup code) — the pattern other libounce S2 apps use. Socket/nifm init
// before any app thread exists matters: lazily initializing the BSD driver
// mid-app coincided with worker-thread connects dying on completion.
extern "C" void userAppInit(void) {
    appletLockExit();
    appletSetAutoSleepDisabled(true);
    fx::platform::connections::networkPreInit();
}
extern "C" void userAppExit(void) {
    fx::platform::connections::ensureNetworkExit();
    appletSetAutoSleepDisabled(false);
    appletUnlockExit();
}
#endif

using fx::bootLog;

int main(int argc, char** argv) {
    if (argc > 0 && argv && argv[0]) fx::g_nroPath = argv[0];
    bootLog("== start ==");

#ifdef __SWITCH__
    {
        Result rr = romfsInit();
        char buf[64];
        snprintf(buf, sizeof(buf), "romfsInit result=0x%X", (unsigned)rr);
        bootLog(buf);
    }
#endif

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    int imgFlags = IMG_INIT_PNG | IMG_INIT_JPG | IMG_INIT_WEBP;
    if ((IMG_Init(imgFlags) & imgFlags) != imgFlags) {
        fprintf(stderr, "IMG_Init: %s\n", IMG_GetError());
        // continue anyway; stb handles images in viewer, thumbs may fail
    }
    bootLog("sdl+ttf ok (network pre-initialized in userAppInit)");

#ifdef __SWITCH__
    // PadState is initialized inside App::init (padInitializeDefault).
    char romfsBuf[64];
    {
        FILE* tf = fopen("romfs:/assets/fonts/Inter-Regular.ttf", "rb");
        if (tf) { fseek(tf, 0, SEEK_END); long n = ftell(tf); fclose(tf); snprintf(romfsBuf, sizeof(romfsBuf), "romfs font test ok (%ld bytes)", n); }
        else snprintf(romfsBuf, sizeof(romfsBuf), "romfs font test FAILED");
    }
    bootLog(romfsBuf);
#endif

    SDL_Window* win = SDL_CreateWindow("File Explorer Premium",
                                       SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                       1920, 1080, SDL_WINDOW_FULLSCREEN);
    if (!win) {
        fprintf(stderr, "CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) {
        fprintf(stderr, "CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_ShowCursor(SDL_DISABLE);
    bootLog("window+renderer ok");

    fx::App app;
    if (!app.init(win, ren)) {
        fprintf(stderr, "App init failed\n");
        bootLog("app init FAILED");
        return 1;
    }
    bootLog("app init ok");

    uint64_t last = SDL_GetTicks();
    bool running = true;
    while (running && !app.quit()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            app.onEvent(e);
        }
        uint64_t now = SDL_GetTicks();
        float dt = (float)(now - last) / 1000.0f;
        last = now;
        if (dt > 0.05f) dt = 0.05f;
        if (dt <= 0) dt = 0.001f;
        app.frame(dt);
        static bool firstFrameLogged = false;
        if (!firstFrameLogged) { firstFrameLogged = true; bootLog("first frame ok"); }
    }
    bootLog("event loop exited");

    app.shutdown();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    IMG_Quit();
    SDL_Quit();

#ifdef __SWITCH__
    romfsExit();
#endif
    return 0;
}
