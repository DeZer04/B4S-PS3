/* B4S: the Android app's native side (PORT_ANDROID_APP), in libmain.so beside the port. GameActivity
 * (SDL2's SDLActivity) loads the library and calls SDL_main on its own thread.
 *
 *  - SDL_main sends stdout/stderr to B4S_LOG_FILE, changes to B4S_WORKDIR, and runs the port's main() on a
 *    thread with a large stack (SDL's Java thread has about 1 MB) with GameActivity's arguments: the
 *    decrypted EBOOT.elf. Everything else the port reads (PS3_VFS_ROOT, the hdd/flash roots, the Vulkan
 *    switches) is in the environment, which GameActivity sets before the library is loaded.
 *  - ps3recomp_vulkan_get_instance_proc_addr (libs/video/rsx_vulkan_backend.c, a weak reference there):
 *    with B4S_GPU_DRIVER and B4S_GPU_HOOK_DIR set, libadrenotools loads a second copy of the system Vulkan
 *    loader with that driver (the bundled Turnip) in place of the phone's, so the loader's WSI still works.
 *  - ps3recomp_pad_overlay (libs/input/cellPad.c, weak there): the on-screen controls
 *    (GameActivity.nativeSetTouchState) laid over PS3 port 0. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <adrenotools/driver.h>
#include <android/log.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TAG "B4S-PS3"

int main(int argc, char** argv); /* port/main.cpp */

struct main_args { int argc; char** argv; int rc; };

static void* run_main(void* p)
{
    struct main_args* a = (struct main_args*)p;
    a->rc = main(a->argc, a->argv);
    return NULL;
}

__attribute__((visibility("default"))) int SDL_main(int argc, char* argv[])
{
    const char* log = getenv("B4S_LOG_FILE");
    if (log && *log) {
        const int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        } else {
            __android_log_print(ANDROID_LOG_ERROR, TAG, "cannot open the log %s: %s", log, strerror(errno));
        }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    const char* dir = getenv("B4S_WORKDIR");
    if (dir && *dir && chdir(dir) != 0)
        fprintf(stderr, "B4S: cannot change to %s: %s\n", dir, strerror(errno));
    fprintf(stderr, "B4S: app start, %d arguments:", argc);
    for (int i = 0; i < argc; ++i) fprintf(stderr, " %s", argv[i]);
    fputc('\n', stderr);
    __android_log_print(ANDROID_LOG_INFO, TAG, "starting the game (log: %s)", log && *log ? log : "logcat only");

    struct main_args a = { argc, argv, 0 };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u * 1024u * 1024u);
    pthread_t t;
    if (pthread_create(&t, &attr, run_main, &a) != 0) {
        fprintf(stderr, "B4S: no thread for main(), running it on SDL's\n");
        run_main(&a);
    } else {
        pthread_join(t, NULL);
    }
    pthread_attr_destroy(&attr);
    fprintf(stderr, "B4S: main returned %d\n", a.rc);
    fflush(stdout);
    return a.rc;
}

/* The driver through libadrenotools; NULL (the backend then opens the phone's libvulkan) when unset or on
 * failure. Asked once, by the backend's first vk_load_library. */
__attribute__((visibility("default"))) PFN_vkGetInstanceProcAddr ps3recomp_vulkan_get_instance_proc_addr(void)
{
    static PFN_vkGetInstanceProcAddr s_gipa;
    static int s_tried;
    if (s_tried) return s_gipa;
    s_tried = 1;
    const char* driver = getenv("B4S_GPU_DRIVER");
    const char* hooks = getenv("B4S_GPU_HOOK_DIR");
    if (!driver || !*driver || !hooks || !*hooks) return NULL;
    char drv_dir[512], hook_dir[512], redirect[600];
    const char* slash = strrchr(driver, '/');
    if (!slash || (size_t)(slash - driver) + 2 > sizeof drv_dir) {
        fprintf(stderr, "B4S: B4S_GPU_DRIVER=%s is not an absolute path\n", driver);
        return NULL;
    }
    memcpy(drv_dir, driver, (size_t)(slash - driver) + 1);
    drv_dir[slash - driver + 1] = 0;
    snprintf(hook_dir, sizeof hook_dir, "%s%s", hooks, hooks[strlen(hooks) - 1] == '/' ? "" : "/");
    /* The driver's own files (its shader cache, config) go to a folder beside it. */
    snprintf(redirect, sizeof redirect, "%sredirect/", drv_dir);
    mkdir(redirect, 0700);
    void* loader = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL,
                                              ADRENOTOOLS_DRIVER_CUSTOM | ADRENOTOOLS_DRIVER_FILE_REDIRECT, NULL,
                                              hook_dir, drv_dir, slash + 1, redirect, NULL);
    PFN_vkGetInstanceProcAddr gipa = loader ? (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr") : NULL;
    if (!gipa) {
        fprintf(stderr, "B4S: libadrenotools could not load %s (hooks in %s); the phone's own driver is used\n",
                driver, hook_dir);
        return NULL;
    }
    fprintf(stderr, "B4S: GPU driver %s through libadrenotools\n", driver);
    return s_gipa = gipa;
}

/* The on-screen controls' last state, in one word so the pad thread reads it whole: bits 0-15 the
 * CELL_PAD_CTRL_* buttons, then each stick (lx, ly, rx, ry) as value + 1 in 9 bits, 0 = not held. */
static uint64_t s_touch;

JNIEXPORT void JNICALL Java_io_github_dezer04_b4sps3_GameActivity_nativeSetTouchState(JNIEnv* env, jclass cls,
                                                                                        jint buttons, jint lx, jint ly,
                                                                                        jint rx, jint ry)
{
    (void)env;
    (void)cls;
    const jint st[4] = { lx, ly, rx, ry };
    uint64_t w = (uint64_t)(buttons & 0xFFFF);
    for (int i = 0; i < 4; ++i) {
        const int v = st[i] < 0 ? 0 : (st[i] > 255 ? 255 : st[i]) + 1;
        w |= (uint64_t)v << (16 + 9 * i);
    }
    __atomic_store_n(&s_touch, w, __ATOMIC_RELEASE);
}

__attribute__((visibility("default"))) int ps3recomp_pad_overlay(unsigned* buttons, int sticks[4])
{
    const uint64_t w = __atomic_load_n(&s_touch, __ATOMIC_ACQUIRE);
    if (!w) return 0;
    *buttons = (unsigned)(w & 0xFFFF);
    for (int i = 0; i < 4; ++i) sticks[i] = (int)((w >> (16 + 9 * i)) & 0x1FF) - 1;
    return 1;
}
