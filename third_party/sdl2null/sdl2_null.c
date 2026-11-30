/* A null SDL2 for headless ps3recomp builds (Android CPU gate): no controllers, no keyboard, and
 * an audio device that drains its queue in real time so the game's audio thread keeps its pace.
 * Covers exactly the SDL2 calls in ps3recomp's cellAudio, cellPad and cellKb. Headers: SDL2 2.32.10
 * (zlib licence, SDL2-LICENSE.txt). */

#include <SDL2/SDL.h>

#include <string.h>
#include <time.h>
#include <unistd.h>

static Uint32 inited;

int SDL_InitSubSystem(Uint32 flags)
{
    inited |= flags;
    return 0;
}

Uint32 SDL_WasInit(Uint32 flags)
{
    return flags ? (inited & flags) : inited;
}

const char *SDL_GetError(void)
{
    return "null SDL2 (headless build)";
}

void SDL_Delay(Uint32 ms)
{
    usleep((useconds_t)ms * 1000);
}

SDL_bool SDL_SetHint(const char *name, const char *value)
{
    (void)name;
    (void)value;
    return SDL_TRUE;
}

int SDL_PeepEvents(SDL_Event *events, int numevents, SDL_eventaction action, Uint32 minType, Uint32 maxType)
{
    (void)events;
    (void)numevents;
    (void)action;
    (void)minType;
    (void)maxType;
    return 0;
}

/* ---- Input: nothing attached. ---- */

int SDL_NumJoysticks(void)
{
    return 0;
}

SDL_bool SDL_IsGameController(int index)
{
    (void)index;
    return SDL_FALSE;
}

SDL_GameController *SDL_GameControllerOpen(int index)
{
    (void)index;
    return NULL;
}

void SDL_GameControllerClose(SDL_GameController *pad)
{
    (void)pad;
}

SDL_bool SDL_GameControllerGetAttached(SDL_GameController *pad)
{
    (void)pad;
    return SDL_FALSE;
}

Sint16 SDL_GameControllerGetAxis(SDL_GameController *pad, SDL_GameControllerAxis axis)
{
    (void)pad;
    (void)axis;
    return 0;
}

Uint8 SDL_GameControllerGetButton(SDL_GameController *pad, SDL_GameControllerButton button)
{
    (void)pad;
    (void)button;
    return 0;
}

SDL_bool SDL_GameControllerHasRumble(SDL_GameController *pad)
{
    (void)pad;
    return SDL_FALSE;
}

int SDL_GameControllerRumble(SDL_GameController *pad, Uint16 low, Uint16 high, Uint32 ms)
{
    (void)pad;
    (void)low;
    (void)high;
    (void)ms;
    return -1;
}

void SDL_GameControllerUpdate(void)
{
}

const char *SDL_GameControllerName(SDL_GameController *pad)
{
    (void)pad;
    return "null";
}

SDL_JoystickGUID SDL_JoystickGetDeviceGUID(int index)
{
    SDL_JoystickGUID guid;
    (void)index;
    memset(&guid, 0, sizeof(guid));
    return guid;
}

SDL_JoystickID SDL_JoystickGetDeviceInstanceID(int index)
{
    (void)index;
    return -1;
}

SDL_Window *SDL_GetKeyboardFocus(void)
{
    return NULL;
}

const Uint8 *SDL_GetKeyboardState(int *numkeys)
{
    static Uint8 keys[SDL_NUM_SCANCODES];
    if (numkeys) {
        *numkeys = SDL_NUM_SCANCODES;
    }
    return keys;
}

/* ---- Audio: one device whose queue drains at the stream's byte rate. ---- */

static Uint32 queued;        /* bytes */
static double bytes_per_sec;
static double last_drain;    /* seconds */
static int paused = 1;

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static void drain(void)
{
    double t = now_sec();
    if (!paused && bytes_per_sec > 0) {
        double played = (t - last_drain) * bytes_per_sec;
        queued = played >= queued ? 0 : queued - (Uint32)played;
    }
    last_drain = t;
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char *device, int iscapture, const SDL_AudioSpec *desired,
                                      SDL_AudioSpec *obtained, int allowed_changes)
{
    (void)device;
    (void)allowed_changes;
    if (iscapture || !desired) {
        return 0;
    }
    if (obtained) {
        *obtained = *desired;
    }
    bytes_per_sec = (double)desired->freq * desired->channels * (SDL_AUDIO_BITSIZE(desired->format) / 8);
    queued = 0;
    last_drain = now_sec();
    paused = 1;
    return 2;
}

void SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on)
{
    (void)dev;
    drain();
    paused = pause_on;
}

int SDL_QueueAudio(SDL_AudioDeviceID dev, const void *data, Uint32 len)
{
    (void)dev;
    (void)data;
    drain();
    queued += len;
    return 0;
}

Uint32 SDL_GetQueuedAudioSize(SDL_AudioDeviceID dev)
{
    (void)dev;
    drain();
    return queued;
}

void SDL_CloseAudioDevice(SDL_AudioDeviceID dev)
{
    (void)dev;
    queued = 0;
    paused = 1;
}
