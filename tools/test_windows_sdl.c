/* Check that the MinGW import library loads the matching SDL runtime. */
#include <SDL3/SDL.h>
#include <stdio.h>

int main(void)
{
    if (SDL_GetVersion() != SDL_VERSION) {
        fprintf(stderr, "SDL headers: %d, runtime: %d\n", SDL_VERSION, SDL_GetVersion());
        return 1;
    }
    if (!SDL_Init(SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    puts(SDL_GetRevision());
    SDL_Quit();
    return 0;
}
