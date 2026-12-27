/* Copyright 2026 Mocktail Project Authors
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef MOCKTAIL_QUICKJS_ENTROPY_H
#define MOCKTAIL_QUICKJS_ENTROPY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Only entropy; no arbitrary path, descriptor or system-call arguments. */
int mocktail_quickjs_entropy(void *opaque, uint8_t *buffer, size_t length);

#ifdef __cplusplus
}
#endif
#endif
