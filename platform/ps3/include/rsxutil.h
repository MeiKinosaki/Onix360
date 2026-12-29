#ifndef ONIX360_PS3_RSXUTIL_H
#define ONIX360_PS3_RSXUTIL_H
#include <ppu-types.h>
#include <rsx/rsx.h>
#define CB_SIZE 0x100000
#define HOST_ADDR_ALIGNMENT (1024 * 1024)
#define HOSTBUFFER_SIZE (32 * 1024 * 1024)
extern gcmContextData *context;
extern u32 curr_fb;
extern u32 display_width;
extern u32 display_height;
void setRenderTarget(u32 index);
void init_screen(void *host_addr, u32 size);
void flip(void);
#endif
