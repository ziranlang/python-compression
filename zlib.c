#include <zlib.h>
#include "py_compression.h"
#include "py_zstream.h"

static Value checksum(Value crc, Value args) {
  Value bytes = zx_get(args, 0);
  bytes = py_contiguous_bytes(bytes);
  if (!py_is_bytes(bytes)) {
    py_throw("TypeError", "a bytes-like object is required");
  }
  Value initial = zx_get(args, 1);
  double seed = py_absent(initial) ? (zxv_truth(crc) ? 0 : 1) : zx_number(initial);
  if (floor(seed) != seed) {
    py_throw("TypeError", "integer checksum required");
  }
  /* Integer conversion already reduces representable seeds modulo 2^32. */
  if (seed < -0x1p63 || seed >= 0x1p63) {
    seed = fmod(seed, 4294967296.0);
  }
  uint32_t value = (uint32_t)(int64_t)seed;
  size_t size;
  uint8_t *input = py_bytes_data(bytes, &size);
  /* py_bytes_data returns a non-null buffer even for an empty input. The
   * portable CRC entry can therefore update the seed directly. */
  value = zxv_truth(crc) ? ziran_zip_crc32(value, input, size)
                         : adler32_z(value, input, size);
  free(input);
  return zxv_number((double)value);
}

static void zx_module_init(void) {
  level_error = define_codec_error("zlib", "error", "Exception");
  zxv_export("error", level_error);
  zxv_export("DEF_BUF_SIZE", zx(PY_ZBUF));
  zxv_export("DEF_MEM_LEVEL", zx(PY_ZMEM));
  zxv_export("ZLIB_VERSION", zx(ZLIB_VERSION));
  zxv_export("ZLIB_RUNTIME_VERSION", zxv_string(zlibVersion()));
  zxv_export("compressobj", zxv_bind(make_stream, zx_bool(0)));
  zxv_export("decompressobj", zxv_bind(make_stream, zx_bool(1)));
  zxv_export("Z_NO_COMPRESSION", zx(Z_NO_COMPRESSION));
  zxv_export("Z_BEST_SPEED", zx(Z_BEST_SPEED));
  zxv_export("Z_BEST_COMPRESSION", zx(Z_BEST_COMPRESSION));
  zxv_export("Z_DEFAULT_COMPRESSION", zx(Z_DEFAULT_COMPRESSION));
  zxv_export("Z_DEFAULT_STRATEGY", zx(Z_DEFAULT_STRATEGY));
  zxv_export("Z_FILTERED", zx(Z_FILTERED));
  zxv_export("Z_HUFFMAN_ONLY", zx(Z_HUFFMAN_ONLY));
  zxv_export("Z_RLE", zx(Z_RLE));
  zxv_export("Z_FIXED", zx(Z_FIXED));
  zxv_export("Z_NO_FLUSH", zx(Z_NO_FLUSH));
  zxv_export("Z_PARTIAL_FLUSH", zx(Z_PARTIAL_FLUSH));
  zxv_export("Z_SYNC_FLUSH", zx(Z_SYNC_FLUSH));
  zxv_export("Z_FULL_FLUSH", zx(Z_FULL_FLUSH));
  zxv_export("Z_FINISH", zx(Z_FINISH));
  zxv_export("Z_BLOCK", zx(Z_BLOCK));
  zxv_export("Z_TREES", zx(Z_TREES));
  zxv_export("compress", zxv_bind(transform, zx(0)));
  zxv_export("decompress", zxv_bind(transform, zx(1)));
  zxv_export("crc32", zxv_bind(checksum, zx_bool(1)));
  zxv_export("adler32", zxv_bind(checksum, zx_bool(0)));
  zxv_export("MAX_WBITS", zx(MAX_WBITS));
  zxv_export("DEFLATED", zx(Z_DEFLATED));
}
