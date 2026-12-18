/* Small type shim for the vendored ORLP Ed25519 verifier.
 * Hosted unit tests use the platform headers; the freestanding kernel uses
 * ZeroOS's fixed-width types and the x86_64 ABI's size_t representation. */
#ifndef ZEROOS_ED25519_PORTABLE_TYPES_H
#define ZEROOS_ED25519_PORTABLE_TYPES_H

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
#include <stddef.h>
#include <stdint.h>
#else
#include "../types.h"
typedef unsigned long size_t;
#ifndef UINT64_C
#define UINT64_C(v) v##ULL
#endif
#ifndef INT64_C
#define INT64_C(v) v##LL
#endif
#ifndef NULL
#define NULL ((void *)0)
#endif
#endif

#endif
