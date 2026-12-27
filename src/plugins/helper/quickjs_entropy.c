/* Copyright 2026 Mocktail Project Authors
 * SPDX-License-Identifier: Apache-2.0
 */
#include "quickjs_entropy.h"

#include <errno.h>
#include <unistd.h>

int mocktail_quickjs_entropy(void *opaque, uint8_t *buffer, size_t length) {
    (void)opaque;
    while (length != 0) {
        /* getentropy accepts at most 256 bytes per call. */
        size_t chunk = length > 256 ? 256 : length;
        int status;
        do {
            status = getentropy(buffer, chunk);
        } while (status != 0 && errno == EINTR);
        if (status != 0)
            return -1;
        buffer += chunk;
        length -= chunk;
    }
    return 0;
}
