#include "py_compression.h"

static void zx_module_init(void) {
  zxv_export("BadGzipFile", define_codec_error("gzip", "BadGzipFile", "OSError"));
  level_error = zxv_import("./zlib.c", "error");
  zxv_export("compress", zxv_bind(transform, zx(2)));
  zxv_export("decompress", zxv_bind(transform, zx(3)));
}
