#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>
#include <ppu-types.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>
#include "rsxutil.h"

#define GCM_LABEL_INDEX 255

gcmContextData *context = NULL;
u32 curr_fb = 0;
static u32 first_fb = 1;
static videoResolution resolution;
u32 display_width, display_height;
static u32 depth_pitch, depth_offset;
static u32 *depth_buffer;
static u32 color_pitch, color_offset[2];
static u32 *color_buffer[2];
static u32 label_value = 1;

static void wait_finish(void)
{
    rsxSetWriteBackendLabel(context, GCM_LABEL_INDEX, label_value);
    rsxFlushBuffer(context);
    while (*(vu32 *)gcmGetLabelAddress(GCM_LABEL_INDEX) != label_value)
        usleep(30);
    ++label_value;
}

static void wait_rsx_idle(void)
{
    rsxSetWriteBackendLabel(context, GCM_LABEL_INDEX, label_value);
    rsxSetWaitLabel(context, GCM_LABEL_INDEX, label_value);
    ++label_value;
    wait_finish();
}

void setRenderTarget(u32 index)
{
    gcmSurface surface;
    memset(&surface, 0, sizeof(surface));
    surface.colorFormat = GCM_SURFACE_X8R8G8B8;
    surface.colorTarget = GCM_SURFACE_TARGET_0;
    surface.colorLocation[0] = GCM_LOCATION_RSX;
    surface.colorOffset[0] = color_offset[index];
    surface.colorPitch[0] = color_pitch;
    surface.colorLocation[1] = GCM_LOCATION_RSX;
    surface.colorLocation[2] = GCM_LOCATION_RSX;
    surface.colorLocation[3] = GCM_LOCATION_RSX;
    surface.colorPitch[1] = 64;
    surface.colorPitch[2] = 64;
    surface.colorPitch[3] = 64;
    surface.depthFormat = GCM_SURFACE_ZETA_Z16;
    surface.depthLocation = GCM_LOCATION_RSX;
    surface.depthOffset = depth_offset;
    surface.depthPitch = depth_pitch;
    surface.type = GCM_SURFACE_TYPE_LINEAR;
    surface.antiAlias = GCM_SURFACE_CENTER_1;
    surface.width = display_width;
    surface.height = display_height;
    surface.x = 0;
    surface.y = 0;
    rsxSetSurface(context, &surface);
}

void init_screen(void *host_addr, u32 size)
{
    rsxInit(&context, CB_SIZE, size, host_addr);

    videoState state;
    videoGetState(0, 0, &state);
    videoGetResolution(state.displayMode.resolution, &resolution);

    videoConfiguration config;
    memset(&config, 0, sizeof(config));
    config.resolution = state.displayMode.resolution;
    config.format = VIDEO_BUFFER_FORMAT_XRGB;
    config.pitch = resolution.width * sizeof(u32);

    wait_rsx_idle();
    videoConfigure(0, &config, NULL, 0);
    videoGetState(0, 0, &state);
    gcmSetFlipMode(GCM_FLIP_VSYNC);

    display_width = resolution.width;
    display_height = resolution.height;
    color_pitch = display_width * sizeof(u32);
    color_buffer[0] = (u32 *)rsxMemalign(64, display_height * color_pitch);
    color_buffer[1] = (u32 *)rsxMemalign(64, display_height * color_pitch);
    depth_pitch = display_width * sizeof(u32);
    depth_buffer = (u32 *)rsxMemalign(64, display_height * depth_pitch * 2);

    if (!color_buffer[0] || !color_buffer[1] || !depth_buffer) {
        fprintf(stderr, "Onix360: RSX framebuffer allocation failed.\n");
        exit(1);
    }

    rsxAddressToOffset(color_buffer[0], &color_offset[0]);
    rsxAddressToOffset(color_buffer[1], &color_offset[1]);
    rsxAddressToOffset(depth_buffer, &depth_offset);
    gcmSetDisplayBuffer(0, color_offset[0], color_pitch, display_width, display_height);
    gcmSetDisplayBuffer(1, color_offset[1], color_pitch, display_width, display_height);
}

static void wait_flip(void)
{
    while (gcmGetFlipStatus() != 0)
        usleep(200);
    gcmResetFlipStatus();
}

void flip(void)
{
    if (!first_fb)
        wait_flip();
    else
        gcmResetFlipStatus();
    gcmSetFlip(context, curr_fb);
    rsxFlushBuffer(context);
    gcmSetWaitFlip(context);
    curr_fb ^= 1;
    setRenderTarget(curr_fb);
    first_fb = 0;
}
