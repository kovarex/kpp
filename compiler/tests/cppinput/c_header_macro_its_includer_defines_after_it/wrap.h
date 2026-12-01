#ifndef WRAP_H
#define WRAP_H

/* The library's calls of the loaded functions, through the symbols (SDL_hidapi_linux.h's, through udev_ctx). */
#define device_open ctx->device_open
#define device_close ctx->device_close

#endif
