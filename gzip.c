#include "py_compression.h"
#include "gzip_file.h"

/* The XML-RPC decoder limits the aggregate inflated size, including
 * concatenated members. Report the limit separately from invalid input. */
static Value bounded(Value unused, Value args) {
  (void)unused;
  Value data = py_contiguous_bytes(zx_get(args, 0)), maximum = zx_get(args, 1);
  if (!py_is_bytes(data)) {
    py_throw("TypeError", "a bytes-like object is required");
  }
  if (!zxv_is_number(maximum) || py_is_float(maximum)) {
    py_throw("TypeError", "an integer is required");
  }
  double n = zx_number(maximum);
  return decode_members(data, zx_null(),
                        n < 0 || n >= UINT32_MAX ? UINT32_MAX : (size_t)n);
}

static void zx_module_init(void) {
  zxv_export("_decode_bounded", zxv_bind(bounded, zx_null()));
  zxv_export("BadGzipFile", define_codec_error("gzip", "BadGzipFile", "OSError"));
  level_error = zxv_import("./zlib.c", "error");
  zxv_export("GzipFile", gzip_file_type());
  zxv_export("open", zxv_bind(gzip_open, zx_null()));
  zxv_export("compress", zxv_bind(transform, zx(2)));
  zxv_export("decompress", zxv_bind(transform, zx(3)));
}
