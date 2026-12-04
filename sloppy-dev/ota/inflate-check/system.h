/* stand-in for firmware/export/system.h: all inflate.c takes from it, for inflate-check */
#ifndef INFLATE_CHECK_SYSTEM_H
#define INFLATE_CHECK_SYSTEM_H
#include <stddef.h>
#include <stdint.h>
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#endif
