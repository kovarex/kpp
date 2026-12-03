/* What every file of the library includes first (curl's curl_setup.h): the configuration, a macro of its own, then
   the header that uses them both and includes no header (curl_setup_once.h). */
#ifndef SETUP_H
#define SETUP_H
#include "config.h"
#define USE_CHUNKS 1
#include "setup_once.h"
#endif
