#ifndef FF7_SEAMLESS_H
#define FF7_SEAMLESS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Stable catalog indices tie the observer and the prepared disc together. */
uint32_t ff7_seamless_file(uint32_t lba, uint32_t bytes);
int ff7_seamless_code_matches(void);

typedef enum FF7LoaderContext {
    FF7_PROGRAM, FF7_FIELD, FF7_BATTLE, FF7_WORLD
} FF7LoaderContext;

typedef struct FF7SeamlessSpan {
    const uint8_t *data;
    uint32_t file;
    FF7LoaderContext context;
} FF7SeamlessSpan;

void ff7_seamless_prepare(void);
/* True only for an entire request covered by one effective file. The returned
 * bytes are borrowed until the next lookup or mounted-disc change. */
int ff7_seamless_lookup(uint32_t lba, uint32_t bytes, FF7SeamlessSpan *span);

#ifdef __cplusplus
}
#endif
#endif
