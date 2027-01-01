#ifndef MACHO_REWRITER_H
#define MACHO_REWRITER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "metamorph.h"

int rewrite_macho_binary(const char *input_path, const char *output_path, bool verbose);
MetaStatus rewrite_macho_buffer(uint8_t *file_buf, size_t file_size, const MetaOptions *opts,
                                MetaStats *stats_out, char *err_buf, size_t err_buf_size);

#endif /* MACHO_REWRITER_H */
