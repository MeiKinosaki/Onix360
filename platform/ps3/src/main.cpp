/*
 * Onix360 PS3 homebrew bootstrap.
 * RSX framebuffer initialization and basic DualShock 3 input.
 * This is a platform diagnostic, not an Xbox 360 emulator runtime.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <io/pad.h>
#include <sysutil/sysutil.h>
#include <rsx/rsx.h>
#include "rsxutil.h"

static volatile int running = 1;
static int pad_initialized = 0;

extern "C" {
static void on_sysutil_event(u64 status, u64 param, void *userdata)
{
    (void)param;
    (void)userdata;
    if (status == SYSUTIL_EXIT_GAME)
        running = 0;
}

static void on_program_exit(void)
{
    if (context) {
        gcmSetWaitFlip(context);
        rsxFinish(context, 1);
    }
}
}

int main(void)
{
    void *host_addr = memalign(HOST_ADDR_ALIGNMENT, HOSTBUFFER_SIZE);
    if (!host_addr) {
        fprintf(stderr, "Onix360: unable to allocate RSX command buffer memory.\n");
        return 1;
    }

    /*
     * Register cleanup before RSX setup: init_screen can terminate the
     * process if framebuffer allocation fails after rsxInit succeeds.
     * Keep host_addr alive until this callback has finished.
     */
    if (atexit(on_program_exit) != 0) {
        fprintf(stderr, "Onix360: unable to register RSX shutdown callback.\n");
        free(host_addr);
        return 1;
    }

    init_screen(host_addr, HOSTBUFFER_SIZE);

    pad_initialized = (ioPadInit(7) == 0);
    if (!pad_initialized)
        fprintf(stderr, "Onix360: controller input unavailable; use the PS3 exit event to quit.\n");

    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, on_sysutil_event, NULL);
    setRenderTarget(curr_fb);

    while (running) {
        sysUtilCheckCallback();

        if (pad_initialized) {
            padInfo info;
            padData data;
            memset(&info, 0, sizeof(info));
            memset(&data, 0, sizeof(data));

            if (ioPadGetInfo(&info) == 0) {
                for (u32 i = 0; i < MAX_PADS; ++i) {
                    if (info.status[i] && ioPadGetData(i, &data) == 0 &&
                        (data.BTN_CROSS || data.BTN_START)) {
                        running = 0;
                        break;
                    }
                }
            }
        }

        if (!running)
            break;

        rsxSetClearColor(context, 0x10182BFF);
        rsxSetClearDepthStencil(context, 0x00FFFFFF);
        rsxClearSurface(context, GCM_CLEAR_R | GCM_CLEAR_G |
                                GCM_CLEAR_B | GCM_CLEAR_A |
                                GCM_CLEAR_Z | GCM_CLEAR_S);
        flip();
    }

    if (pad_initialized)
        ioPadEnd();

    /* host_addr remains valid until the atexit RSX shutdown callback. */
    return 0;
}
