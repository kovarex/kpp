/* What every file of the library includes first, which includes the configuration of the platform it is built for
   (curl's curl_setup.h: config-win32.h on Windows, curl_config.h, which a configure script writes, on Linux and
   FreeBSD). */
#ifndef SETUP_H
#define SETUP_H
#ifdef _WIN32
#  include "config_windows.h"
#else
#  include "config_unix.h"
#endif
#endif
