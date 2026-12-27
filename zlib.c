#include "py_compression.h"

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
  if (zxv_truth(crc)) {
    value = ziran_zip_crc32(value, input, size);
  } else {
    /* Combine the codec's Adler-32 with the caller's initial state. */
    unsigned digest = adler(input, size);
    unsigned delta = ((value & 65535) + 65520) % 65521;
    unsigned a = ((digest & 65535) + delta) % 65521;
    unsigned b = ((digest >> 16) + (value >> 16) + delta * (size % 65521)) % 65521;
    value = a | (b << 16);
  }
  free(input);
  return zxv_number((double)value);
}

static void zx_module_init(void) {
  level_error = define_codec_error("zlib", "error", "Exception");
  zxv_export("error", level_error);
  zxv_export("DEF_BUF_SIZE", zx(16384));
  zxv_export("Z_NO_COMPRESSION", zx(0));
  zxv_export("Z_BEST_SPEED", zx(1));
  zxv_export("Z_BEST_COMPRESSION", zx(9));
  zxv_export("compress", zxv_bind(transform, zx(0)));
  zxv_export("decompress", zxv_bind(transform, zx(1)));
  zxv_export("crc32", zxv_bind(checksum, zx_bool(1)));
  zxv_export("adler32", zxv_bind(checksum, zx_bool(0)));
  zxv_export("MAX_WBITS", zx(15));
  zxv_export("DEFLATED", zx(8));
  zxv_export("Z_DEFAULT_COMPRESSION", zx(-1));
}
