#ifndef PAYLOAD_H
#define PAYLOAD_H

#include <stdint.h>

/**
 * On MacOS the symbol name must not be prefixed with an underscore when 
 * using extern symbole.
 */
#ifdef __APPLE__
#define CDECL_NORM(x) x
#else
#define CDECL_NORM(x) _ ## x
#endif /* __APPLE__ */

#define payload_64 CDECL_NORM(payload)
#define payload_64_size CDECL_NORM(payload_size)

extern uint8_t	payload_64;
extern uint64_t	payload_64_size;

#define wd_payload &payload_64
#define wd_payload_size payload_64_size

#endif /* PAYLOAD_H */